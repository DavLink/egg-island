/* Egg Island - NES hardware runtime (CPU interpreter, MMC3, PPU, input).
 * The ROM is loaded at runtime from the user's file; nothing from the game is compiled in. */
#ifndef NES_H
#define NES_H
#include <stdint.h>
#include <stddef.h>
#include "apu.h"

typedef struct {
    /* CPU */
    uint8_t a, x, y, s, p;
    uint16_t pc;
    uint64_t cycles;
    int nmi_pending;
    /* memory */
    uint8_t ram[0x800];
    uint8_t *prg; size_t prg_size;      /* PRG-ROM */
    uint8_t *chr; size_t chr_size;      /* CHR-ROM */
    uint8_t prg_ram[0x2000];
    /* MMC3 */
    uint8_t bank_select, regs[8], mirroring, irq_latch, irq_counter, irq_enabled, irq_reload;
    int irq_pending;
    /* PPU */
    uint8_t ppuctrl, ppumask, ppustatus, oamaddr, ppudata_buf;
    uint16_t v, t; uint8_t fine_x, w;
    uint8_t vram[0x800], palette[32], oam[256];
    int scanline; uint64_t frame;
    uint64_t dot_base;           /* PPU dots elapsed at the start of the current frame (absolute timeline) */
    uint64_t nmi_cycle;          /* earliest cycle at which the next NMI can be taken */
    uint64_t io_safe_cycle;      /* during vblank: last cycle before rendering resumes (0 while rendering) */
    /* input */
    uint8_t pad[2], pad_shift[2], strobe;
    /* options (not part of the emulated machine) */
    uint8_t opt_no_sprite_limit;   /* draw all sprites on a line instead of the NES limit of 8 */
    uint8_t is_shadow;             /* oracle copy: no audio */
    /* ---- everything above is the machine state copied by the oracle (offsetof(NES, apu)) ---- */
    APU apu;
    uint32_t framebuffer[256 * 240];
    uint8_t line_sprite[256];      /* 1 where the last rendered line shows a sprite pixel (widescreen edge repair) */
    uint16_t line_scroll_x[240];   /* PPU horizontal scroll (0-511) used for each line, for widescreen */
    /* widescreen (port option, not machine state) */
    int ws_margin;                 /* 0 = off */
    uint32_t *ws_fb;               /* (256 + 2*margin) x 240, filled line by line while the PPU renders */
    struct WsObj { int16_t x; uint8_t y, frame, flags, frameset, drawn; } ws_obj_build[16], ws_obj_shown[16];
                                   /* objects as DrawObjectMetasprite ($E68B) saw them: build = since the last
                                    * OAM DMA, shown = what built the sprites the PPU shows now */
    uint8_t ws_lock_left, ws_lock_right; uint16_t ws_lock_cam;
    uint8_t ws_sec_mask, ws_sec_val, ws_sec_area, ws_sec_valid;
    int32_t ws_black_edge; int ws_black_sec;
    uint8_t ws_level_area, ws_level_ok, ws_vscroll; uint16_t ws_first_cam_y;   /* level loaded / camera moved vertically */   /* map x left of which the left margin is black */   /* camera section rule seen at bank B $AAB4 */   /* camera scroll locks as seen by widescreen */
    uint8_t ws_snap[0x800];        /* RAM at the last OAM DMA: what the sprites on screen were built from */
} NES;

int  nes_load(NES *n, const char *path);
void nes_reset(NES *n);
uint8_t nes_read(NES *n, uint16_t addr);
void nes_write(NES *n, uint16_t addr, uint8_t val);
void nes_run_frame(NES *n);                 /* runs CPU + PPU for one video frame (262 lines) */
int  cpu_step(NES *n);                      /* interpreter: executes one instruction, returns cycles */
void cpu_nmi(NES *n);
void cpu_irq(NES *n);
uint8_t prg_bank_of(NES *n, uint16_t addr); /* which 8 KB PRG bank is mapped at addr (>= $8000) */
void ppu_render_line(NES *n, int line);
void ppu_write_ppm(NES *n, const char *path);
uint32_t nes_ram_hash(NES *n);
void ws_render(NES *n, uint32_t *out, int margin);   /* widescreen picture, (256+2*margin) x 240 */
void ws_render_line(NES *n, int line);              /* margins of one line, called while rendering */
int ws_selftest(NES *n);
void ws_render_objects(NES *n, uint32_t *out, int margin);   /* objects outside 0..255, into the margins */
void ws_update_locks(NES *n);   /* at each OAM DMA snapshot */
extern int ws_spawn_extra;
/* Port option: extra CPU time per frame, in scanlines, run after the last visible line (the PPU is idle there)
 * so busy frames finish before the next NMI instead of slowing the game down. The APU is held still meanwhile,
 * so audio keeps its speed. 0 = original timing (used with widescreen, which keeps more objects alive). */
extern int nes_overclock_lines;
extern int apu_frozen;                                       /* 1 while the overclock lines run */
/* widescreen patches by game address (ws_patches.txt, compiled into gen/ws_table.c by build.py) */
enum { WS_HOOK, WS_WSHOOK, WS_WSJUMP, WS_IMM };
typedef struct { uint8_t bank, kind; uint16_t addr; void (*fn)(void); } WsPatch;
extern const WsPatch ws_patches[]; extern const int ws_patch_count;
void cpu_call_interp(NES *n, uint16_t target, uint16_t jsr_site);   /* JSR + run to the RTS (interpreter) */
extern int ws_check;                                          /* 1 = collect self-check statistics */                                    /* extra spawn distance (pixels), 0 = original */                              /* per mille of playfield pixels matching the PPU */
/* APU write logging, used by the oracle so hand-written routines keep the original's audio timing */
typedef struct { uint64_t cycle; uint16_t addr; uint8_t val; } ApuWrite;
typedef struct { ApuWrite w[2048]; int len; } ApuWriteLog;
extern ApuWriteLog *apu_shadow_log;   /* non-NULL: APU writes of the shadow machine are recorded here */
extern ApuWriteLog *apu_capture;      /* non-NULL: APU writes of the real machine are recorded, not applied */
int nes_is_expected_game(NES *n);              /* 1 if the loaded ROM is the NES game the port is made for */
int  rom_path_recall(const char *ini, char *out, int size);   /* last ROM used (egg_island.ini), 0 if none */
void rom_path_remember(const char *ini, const char *rom);
int nes_save_state(NES *n, const char *path);    /* 0 = ok */
int nes_load_state(NES *n, const char *path);
uint32_t nes_live_ram_hash(NES *n);

/* hook: called by nes_run_frame to execute CPU code until the given cycle count.
 * The default is the interpreter; the recompiled build replaces it. */
extern void (*cpu_run_until)(NES *n, uint64_t cycle);
extern void (*nmi_trace)(NES *n);            /* optional: called at every NMI entry (verification) */
void cpu_run_until_interp(NES *n, uint64_t cycle);
#endif

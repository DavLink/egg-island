/* Egg Island - NES hardware runtime: the machine state and the interfaces between its parts.
 *
 *   cpu.c         6502 interpreter (the reference CPU; the recompiled code falls back to it)
 *   nes.c         memory map, MMC3 mapper, scanline PPU, frame loop, save states
 *   apu.c         sound
 *   widescreen.c  the extra columns left and right of the picture (port option)
 *   ws_hooks.c    widescreen hooks at game addresses (see ws_patches.txt)
 *
 * The ROM is loaded at runtime from the user's file; nothing from the game is compiled in. */
#ifndef NES_H
#define NES_H
#include <stdint.h>
#include <stddef.h>
#include "apu.h"

#define WS_MARGIN          64   /* widescreen: pixels added on each side in 16:10 (384x240 picture) */
#define WS_MARGIN_MIN       8   /* "auto" follows the window's shape between these (272 to 470 pixels wide); more than */
#define WS_MARGIN_MAX     107   /* 128 would not fit frozen[] in widescreen.c */
#define WS_OVERCLOCK_LINES 80   /* widescreen: extra CPU scanlines per frame (more objects are alive at once) */
#define WS_WIDTH (256 + 2 * WS_MARGIN)
#define WS_WIDTH_MAX (256 + 2 * WS_MARGIN_MAX)

/* The field order and types are part of the save-state format: add new fields only at the end. */
typedef struct {
    /* ---- CPU ---- */
    uint8_t a, x, y, s, p;
    uint16_t pc;
    uint64_t cycles;
    int nmi_pending;
    /* ---- memory ---- */
    uint8_t ram[0x800];
    uint8_t *prg; size_t prg_size;          /* PRG-ROM (from the user's file) */
    uint8_t *chr; size_t chr_size;          /* CHR-ROM (from the user's file) */
    uint8_t prg_ram[0x2000];
    /* ---- MMC3 mapper ---- */
    uint8_t bank_select, regs[8], mirroring, irq_latch, irq_counter, irq_enabled, irq_reload;
    int irq_pending;
    /* ---- PPU ---- */
    uint8_t ppuctrl, ppumask, ppustatus, oamaddr, ppudata_buf;
    uint16_t v, t;                          /* current / temporary VRAM address ("loopy" registers) */
    uint8_t fine_x, w;                      /* fine X scroll, first/second write toggle */
    uint8_t vram[0x800], palette[32], oam[256];
    int scanline; uint64_t frame;
    uint64_t dot_base;       /* PPU dots elapsed at the start of the current frame (absolute timeline) */
    uint64_t nmi_cycle;      /* earliest cycle at which the next NMI can be taken */
    uint64_t io_safe_cycle;  /* during vblank: last cycle before rendering resumes (0 while rendering) */
    /* ---- input ---- */
    uint8_t pad[2], pad_shift[2], strobe;
    /* ---- options (not part of the emulated machine) ---- */
    uint8_t opt_no_sprite_limit;            /* draw all sprites on a line instead of the NES limit of 8 */
    uint8_t is_shadow;                      /* oracle copy of the machine: no audio, no hooks */

    /* ==== everything above is the machine state copied by the oracle (offsetof(NES, apu)) ==== */

    APU apu;
    uint32_t framebuffer[256 * 240];
    uint8_t line_sprite[256];       /* 1 where the line just rendered shows a sprite pixel */
    uint16_t line_scroll_x[240];    /* PPU horizontal scroll (0-511) used for each line */

    /* ---- widescreen (port option) ---- */
    int ws_margin;                  /* extra pixels on each side, 0 = off */
    uint32_t *ws_fb;                /* (256 + 2*margin) x 240, filled line by line while the PPU renders */
    /* objects as the game's sprite builder ($E68B) saw them: build = since the last OAM DMA,
     * shown = the ones that built the sprites the PPU shows now */
    struct WsObj { int16_t x; uint8_t y, frame, flags, frameset, drawn; } ws_obj_build[16], ws_obj_shown[16];
    /* camera scroll locks: a locked side's margin is black (the player can't go there) */
    uint8_t ws_lock_left, ws_lock_right;
    uint16_t ws_lock_cam;           /* camera X when the locks were last seen (a lock holds until it moves) */
    /* camera section rule recorded at bank B $AAB4: the camera can't scroll back past a section start */
    uint8_t ws_sec_mask, ws_sec_val, ws_sec_area, ws_sec_valid;
    int32_t ws_black_edge;          /* map X left of which the left margin is black */
    int ws_black_sec;               /* section that ws_black_edge belongs to */
    /* which level is loaded (margins also during its fades) and whether its camera moved vertically */
    uint8_t ws_level_area, ws_level_ok, ws_vscroll;
    uint16_t ws_first_cam_y;
    uint8_t ws_snap[0x800];         /* RAM at the last OAM DMA: what the sprites on screen were built from */
} NES;

/* ---- machine (nes.c, cpu.c) ---- */
int  nes_load(NES *n, const char *path);
void nes_reset(NES *n);
uint8_t nes_read(NES *n, uint16_t addr);
void nes_write(NES *n, uint16_t addr, uint8_t val);
void nes_run_frame(NES *n);                 /* runs CPU + PPU for one video frame (262 lines) */
int  cpu_step(NES *n);                      /* interpreter: executes one instruction, returns cycles */
void cpu_nmi(NES *n);
void cpu_irq(NES *n);
void cpu_call_interp(NES *n, uint16_t target, uint16_t jsr_site);   /* JSR + run to the RTS */
uint8_t prg_bank_of(NES *n, uint16_t addr); /* which 8 KB PRG bank is mapped at addr (>= $8000) */
void ppu_render_line(NES *n, int line);
void ppu_write_ppm(NES *n, const char *path);
uint32_t nes_ram_hash(NES *n);
uint32_t nes_live_ram_hash(NES *n);
int  nes_save_state(NES *n, const char *path);    /* 0 = ok */
int  nes_load_state(NES *n, const char *path);
/* the same with head_len bytes written before the state / the state read from offset bytes in (save files) */
int  nes_save_state_ex(NES *n, const char *path, const void *head, size_t head_len);
int  nes_load_state_at(NES *n, const char *path, long offset);
size_t nes_state_file_size(void);                 /* bytes a state takes in a file */
size_t nes_snapshot_size(void);                 /* rewind snapshots: machine + widescreen state, no picture */
void nes_snapshot(const NES *n, uint8_t *out);
void nes_restore(NES *n, const uint8_t *in);
int  nes_is_expected_game(NES *n);                /* 1 if the loaded ROM is the game the port is made for */
int  rom_path_recall(const char *ini, char *out, int size);   /* last ROM used (egg_island.ini), 0 if none */
void rom_path_remember(const char *ini, const char *rom);

/* Executes CPU code until the given cycle count. The default is the interpreter; the recompiled build
 * replaces it. */
extern void (*cpu_run_until)(NES *n, uint64_t cycle);
void cpu_run_until_interp(NES *n, uint64_t cycle);
extern void (*nmi_trace)(NES *n);            /* optional: called at every NMI entry (verification) */

/* Extra CPU time per frame, in scanlines, run after the last visible line (the PPU is idle there), so busy
 * frames finish before the next NMI instead of slowing the game down. The APU is held still meanwhile, so
 * audio keeps its speed. 0 = original timing. */
extern int nes_overclock_lines;
extern int apu_frozen;                       /* 1 while the overclock lines run */

/* ---- widescreen (widescreen.c, ws_hooks.c) ---- */
extern int ws_spawn_extra;                   /* extra spawn distance in pixels, 0 = original game */
extern int ws_check;                         /* 1 = collect self-check statistics */
void ws_render(NES *n, uint32_t *out, int margin);            /* whole picture at once (old method, tests) */
void ws_render_line(NES *n, int line);                        /* margins of one line, called while rendering */
void ws_render_objects(NES *n, uint32_t *out, int margin);    /* objects outside 0..255, into the margins */
extern uint8_t ppu_line_oam[256];             /* OAM index per pixel of the line just rendered (0xFF none) */
void ws_set_fix_vscroll(int on);                            /* 4:3: repair vertical-scroll rows */
int ws_fix_vscroll_on(void);
void ws_snapshot_plain(NES *n);
void ws_fix_line(NES *n, int line);
void ws_update_locks(NES *n);                                 /* at each OAM DMA snapshot */
/* front ends: turn widescreen on/off or change its width (margins, spawn distance, overclock, no sprite limit while on);
 * margin: 0 = off, else pixels on each side (WS_MARGIN_MIN..WS_MARGIN_MAX); buf holds (256 + 2 * margin) x 240 pixels
 * and is filled line by line during each frame */
void ws_enable(NES *n, uint32_t *buf, int margin);
int  ws_selftest(NES *n);                    /* per mille of playfield pixels the margin renderer reproduces */

/* Widescreen patches by game address: ws_patches.txt, compiled into gen/ws_table.c by build.py and applied
 * by the interpreter (the recompiled code gets them inline from recomp.py). */
enum { WS_HOOK, WS_WSHOOK, WS_WSJUMP, WS_IMM, WS_OPTJUMP, WS_OPTIMM };

/* Gameplay options (launcher Gameplay tab), applied by the opt* patches of ws_patches.txt. 0 = original game. */
void opt_frame(NES *n);                         /* before every frame: the lives' ones digit (ws_hooks.c) */
extern int opt_inf_energy, opt_inf_lives, opt_big_inventory, opt_start_items, opt_all_stages, opt_skip_eggs, opt_egg_choice;
typedef struct { uint8_t bank, kind; uint16_t addr; void (*fn)(void); } WsPatch;
extern const WsPatch ws_patches[];
extern const int ws_patch_count;

/* ---- APU write logging, used by the oracle so replacement routines keep the original's audio timing ---- */
typedef struct { uint64_t cycle; uint16_t addr; uint8_t val; } ApuWrite;
typedef struct { ApuWrite w[2048]; int len; } ApuWriteLog;
extern ApuWriteLog *apu_shadow_log;   /* non-NULL: APU writes of the shadow machine are recorded here */
extern ApuWriteLog *apu_capture;      /* non-NULL: APU writes of the real machine are recorded, not applied */
#endif

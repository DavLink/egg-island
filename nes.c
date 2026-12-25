/* NES hardware for the port: bus, MMC3 (mapper 4), PPU (scanline renderer), controllers.
 * Accuracy target: what Adventure Island II needs (scroll splits via sprite-0 hit, MMC3 banking). */
#include "nes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#ifdef _WIN32
#include <io.h>
__declspec(dllimport) int __stdcall MoveFileExA(const char *from, const char *to, unsigned long flags);
#else
#include <unistd.h>
#endif

const uint32_t nes_palette_rgb[64] = {
    0x545454,0x001E74,0x081090,0x300088,0x440064,0x5C0030,0x540400,0x3C1800,0x202A00,0x083A00,0x004000,0x003C00,0x00323C,0x000000,0x000000,0x000000,
    0x989698,0x084CC4,0x3032EC,0x5C1EE4,0x8814B0,0xA01464,0x982220,0x783C00,0x545A00,0x287200,0x087C00,0x007628,0x006678,0x000000,0x000000,0x000000,
    0xECEEEC,0x4C9AEC,0x787CEC,0xB062EC,0xE454EC,0xEC58B4,0xEC6A64,0xD48820,0xA0AA00,0x74C400,0x4CD020,0x38CC6C,0x38B4CC,0x3C3C3C,0x000000,0x000000,
    0xECEEEC,0xA8CCEC,0xBCBCEC,0xD4B2EC,0xECAEEC,0xECAED4,0xECB4B0,0xE4C490,0xCCD278,0xB4DE78,0xA8E290,0x98E2B4,0xA0D6E4,0xA0A2A0,0x000000,0x000000,
};

/* ------------------------------------------------------------------ loading */
int nes_load(NES *n, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return -1; }
    uint8_t h[16];
    if (fread(h, 1, 16, f) != 16 || memcmp(h, "NES\x1A", 4)) { fprintf(stderr, "not an iNES file\n"); fclose(f); return -1; }
    if (((h[6] >> 4) | (h[7] & 0xF0)) != 4) { fprintf(stderr, "expected mapper 4 (MMC3)\n"); fclose(f); return -1; }
    n->prg_size = h[4] * 16384; n->chr_size = h[5] * 8192;
    n->prg = malloc(n->prg_size); n->chr = malloc(n->chr_size);
    if (fread(n->prg, 1, n->prg_size, f) != n->prg_size || fread(n->chr, 1, n->chr_size, f) != n->chr_size) {
        fprintf(stderr, "short file\n"); fclose(f); return -1;
    }
    fclose(f);
    return 0;
}

void nes_reset(NES *n) {
    memset(n->ram, 0, sizeof n->ram);
    n->a = n->x = n->y = 0; n->s = 0xFD; n->p = 0x24;
    n->bank_select = 0; memset(n->regs, 0, 8);
    n->regs[6] = 0; n->regs[7] = 1;
    n->ppuctrl = n->ppumask = n->ppustatus = 0; n->w = 0;
    n->scanline = 0; n->frame = 0; n->cycles = 0; n->dot_base = 0;
    apu_init(&n->apu, 44100);
    n->pc = nes_read(n, 0xFFFC) | (nes_read(n, 0xFFFD) << 8);
}

/* ------------------------------------------------------------------ MMC3 */
uint8_t prg_bank_of(NES *n, uint16_t addr) {
    int nb = (int)(n->prg_size / 8192);
    int slot = (addr - 0x8000) >> 13;            /* 0..3 */
    int mode = (n->bank_select >> 6) & 1;
    switch (slot) {
    case 0: return mode ? nb - 2 : (n->regs[6] % nb);
    case 1: return n->regs[7] % nb;
    case 2: return mode ? (n->regs[6] % nb) : nb - 2;
    default: return nb - 1;
    }
}
static uint32_t chr_addr(NES *n, uint16_t a) {
    if (n->bank_select & 0x80) a ^= 0x1000;      /* CHR A12 inversion */
    uint32_t bank;
    if (a < 0x0800) bank = (n->regs[0] & 0xFE) * 1024 + a;
    else if (a < 0x1000) bank = (n->regs[1] & 0xFE) * 1024 + (a - 0x0800);
    else bank = n->regs[2 + ((a - 0x1000) >> 10)] * 1024 + (a & 0x3FF);
    return bank % n->chr_size;
}

/* ------------------------------------------------------------------ PPU memory */
static uint16_t nt_index(NES *n, uint16_t a) {
    a &= 0x0FFF;
    if (n->mirroring & 1) return ((a >> 1) & 0x400) | (a & 0x3FF);  /* horizontal */
    return a & 0x7FF;                                                /* vertical */
}
uint8_t ppu_peek(NES *n, uint16_t a);
static uint8_t ppu_read(NES *n, uint16_t a) {
    a &= 0x3FFF;
    if (a < 0x2000) return n->chr[chr_addr(n, a)];
    if (a < 0x3F00) return n->vram[nt_index(n, a)];
    a &= 0x1F; if ((a & 0x13) == 0x10) a &= 0x0F;
    return n->palette[a];
}
static void ppu_write(NES *n, uint16_t a, uint8_t v) {
    a &= 0x3FFF;
    if (a < 0x2000) return;                       /* CHR-ROM */
    if (a < 0x3F00) { n->vram[nt_index(n, a)] = v; return; }
    a &= 0x1F; if ((a & 0x13) == 0x10) a &= 0x0F;
    n->palette[a] = v & 0x3F;
}

/* side-effect-free PPU memory read (pattern tables via MMC3, nametables, palette) */
uint8_t ppu_peek(NES *n, uint16_t a) { return ppu_read(n, a); }

/* ------------------------------------------------------------------ CPU bus */
ApuWriteLog *apu_shadow_log, *apu_capture;
uint8_t nes_read(NES *n, uint16_t addr) {
    if (addr < 0x2000) return n->ram[addr & 0x7FF];
    if (addr < 0x4000) {
        switch (addr & 7) {
        case 2: {                                    /* PPUSTATUS: reading clears vblank and the write toggle */
            uint8_t r = (n->ppustatus & 0xE0) | (n->ppudata_buf & 0x1F);
            n->ppustatus &= 0x7F; n->w = 0;
            return r;
        }
        case 4: return n->oam[n->oamaddr];
        case 7: {
            uint8_t r;
            if ((n->v & 0x3FFF) >= 0x3F00) { r = ppu_read(n, n->v); n->ppudata_buf = ppu_read(n, n->v - 0x1000); }
            else { r = n->ppudata_buf; n->ppudata_buf = ppu_read(n, n->v); }
            n->v += (n->ppuctrl & 4) ? 32 : 1;
            return r;
        }
        }
        return 0;
    }
    if (addr == 0x4016 || addr == 0x4017) {
        int i = addr & 1;
        uint8_t r = n->pad_shift[i] & 1;
        if (!n->strobe) n->pad_shift[i] = (n->pad_shift[i] >> 1) | 0x80;
        return r | 0x40;
    }
    if (addr == 0x4015) return n->is_shadow ? 0 : apu_read_status(&n->apu);
    if (addr < 0x6000) return 0;
    if (addr < 0x8000) return n->prg_ram[addr & 0x1FFF];
    return n->prg[prg_bank_of(n, addr) * 8192 + (addr & 0x1FFF)];
}

/* debugging: PPU_LOG=1 prints PPUCTRL/scroll/address writes with the scanline they happen on */
static void log_ppu_write(NES *n, uint16_t addr, uint8_t v) {
    static int log = -1;
    if (log < 0) log = getenv("PPU_LOG") != NULL;
    if (!log || !((addr & 7) == 5 || (addr & 7) == 6 || (addr & 7) == 0)) return;
    int line = (int)(((long long)n->cycles * 3 - (long long)n->dot_base) / 341);
    fprintf(stderr, "ppu line %d reg %d = %02X\n", line, addr & 7, v);
}

/* OAM DMA ($4014): copy a RAM page to OAM. For widescreen this is also the moment the sprites on screen were
 * built from the game's state, so RAM is snapshotted and the recorded objects become "shown". */
static void oam_dma(NES *n, uint8_t page) {
    for (int i = 0; i < 256; i++) n->oam[(n->oamaddr + i) & 0xFF] = nes_read(n, (page << 8) | i);
    if (n->ws_margin && !n->is_shadow) {
        memcpy(n->ws_snap, n->ram, sizeof n->ws_snap);
        ws_update_locks(n);
        memcpy(n->ws_obj_shown, n->ws_obj_build, sizeof n->ws_obj_shown);
        for (int i = 0; i < 16; i++) n->ws_obj_build[i].drawn = 0;
    } else if (!n->is_shadow && ws_fix_vscroll_on()) ws_snapshot_plain(n);
    n->cycles += 513 + (n->cycles & 1);
}

/* APU register write: recorded when the oracle asks for it, otherwise applied at the current cycle */
static void apu_register_write(NES *n, uint16_t addr, uint8_t v) {
    ApuWriteLog *log = n->is_shadow ? apu_shadow_log : apu_capture;
    if (log) {
        if (log->len < 2048) { ApuWrite *e = &log->w[log->len++]; e->cycle = n->cycles; e->addr = addr; e->val = v; }
        return;
    }
    if (n->is_shadow) return;
    if (!apu_frozen) apu_run(&n->apu, n->cycles);
    apu_write(&n->apu, addr, v);
    static int trace = -1;                           /* debugging: APU_LOG=1 prints every APU write */
    if (trace < 0) trace = getenv("APU_LOG") != NULL;
    if (trace) fprintf(stderr, "apu %llu %04X=%02X\n", (unsigned long long)n->cycles, addr, v);
}

uint8_t ppu_line_oam[256];   /* widescreen: OAM index of each sprite pixel of the line just rendered, 0xFF none */

void nes_write(NES *n, uint16_t addr, uint8_t v) {
    if (addr < 0x2000) { n->ram[addr & 0x7FF] = v; return; }
    if (addr < 0x4000) {
        if (!n->is_shadow) log_ppu_write(n, addr, v);
        switch (addr & 7) {
        case 0:
            if ((v & 0x80) && !(n->ppuctrl & 0x80) && (n->ppustatus & 0x80)) n->nmi_pending = 1;
            n->ppuctrl = v; n->t = (n->t & 0xF3FF) | ((v & 3) << 10); break;
        case 1: n->ppumask = v; break;
        case 3: n->oamaddr = v; break;
        case 4: n->oam[n->oamaddr++] = v; break;
        case 5:
            if (!n->w) { n->t = (n->t & ~0x1F) | (v >> 3); n->fine_x = v & 7; n->w = 1; }
            else { n->t = (n->t & 0x8C1F) | ((v & 7) << 12) | ((v & 0xF8) << 2); n->w = 0; }
            break;
        case 6:
            if (!n->w) { n->t = (n->t & 0x00FF) | ((v & 0x3F) << 8); n->w = 1; }
            else { n->t = (n->t & 0xFF00) | v; n->v = n->t; n->w = 0; }
            break;
        case 7: ppu_write(n, n->v, v); n->v += (n->ppuctrl & 4) ? 32 : 1; break;
        }
        return;
    }
    if (addr == 0x4014) { oam_dma(n, v); return; }
    if (addr == 0x4016) {
        n->strobe = v & 1;
        if (n->strobe) { n->pad_shift[0] = n->pad[0]; n->pad_shift[1] = n->pad[1]; }
        return;
    }
    if (addr >= 0x4000 && addr <= 0x4017) { apu_register_write(n, addr, v); return; }
    if (addr < 0x6000) return;
    if (addr < 0x8000) { n->prg_ram[addr & 0x1FFF] = v; return; }
    switch (addr & 0xE001) {
    case 0x8000: n->bank_select = v; break;
    case 0x8001: n->regs[n->bank_select & 7] = v; break;
    case 0xA000: n->mirroring = v & 1; break;
    case 0xA001: break;
    case 0xC000: n->irq_latch = v; break;
    case 0xC001: n->irq_counter = 0; n->irq_reload = 1; break;
    case 0xE000: n->irq_enabled = 0; n->irq_pending = 0; break;
    case 0xE001: n->irq_enabled = 1; break;
    }
}

/* ------------------------------------------------------------------ rendering */
static void incr_y(NES *n) {
    if ((n->v & 0x7000) != 0x7000) { n->v += 0x1000; return; }
    n->v &= ~0x7000;
    int y = (n->v & 0x03E0) >> 5;
    if (y == 29) { y = 0; n->v ^= 0x0800; }
    else if (y == 31) y = 0;
    else y++;
    n->v = (n->v & ~0x03E0) | (y << 5);
}

void ppu_render_line(NES *n, int line) {
    uint8_t bg[256 + 16], bgpal[256 + 16];
    uint32_t *out = &n->framebuffer[line * 256];
    int show_bg = n->ppumask & 0x08, show_sp = n->ppumask & 0x10;
    memset(bg, 0, sizeof bg); memset(bgpal, 0, sizeof bgpal);
    if (show_bg) {
        uint16_t vv = n->v;
        uint16_t base = (n->ppuctrl & 0x10) ? 0x1000 : 0;
        for (int tile = 0; tile < 33; tile++) {
            uint8_t id = ppu_read(n, 0x2000 | (vv & 0x0FFF));
            uint8_t at = ppu_read(n, 0x23C0 | (vv & 0x0C00) | ((vv >> 4) & 0x38) | ((vv >> 2) & 7));
            int shift = ((vv >> 4) & 4) | (vv & 2);
            uint8_t pal = (at >> shift) & 3;
            int fy = (vv >> 12) & 7;
            uint8_t lo = ppu_read(n, base + id * 16 + fy), hi = ppu_read(n, base + id * 16 + fy + 8);
            for (int i = 0; i < 8; i++) {
                int px = tile * 8 + i - n->fine_x;
                if (px < 0 || px >= 256) continue;
                uint8_t c = ((lo >> (7 - i)) & 1) | (((hi >> (7 - i)) & 1) << 1);
                bg[px] = c; bgpal[px] = pal;
            }
            if ((vv & 0x1F) == 31) { vv &= ~0x1F; vv ^= 0x0400; } else vv++;
        }
        if (!(n->ppumask & 0x02)) for (int i = 0; i < 8; i++) bg[i] = 0;
    }
    /* sprites */
    uint8_t sp[256], sppal[256], spbehind[256], sp0[256], spi[256];
    memset(sp, 0, sizeof sp); memset(sp0, 0, sizeof sp0);
    if (show_sp) {
        int h = (n->ppuctrl & 0x20) ? 16 : 8, count = 0;
        int limit = n->opt_no_sprite_limit ? 64 : 8;
        for (int i = 0; i < 64 && count < limit; i++) {
            int y = n->oam[i * 4] + 1, row = line - y;
            if (row < 0 || row >= h) continue;
            count++;
            uint8_t tile = n->oam[i * 4 + 1], attr = n->oam[i * 4 + 2], x = n->oam[i * 4 + 3];
            if (attr & 0x80) row = h - 1 - row;
            uint16_t addr;
            if (h == 16) addr = ((tile & 1) ? 0x1000 : 0) + (tile & 0xFE) * 16 + (row >= 8 ? 16 : 0) + (row & 7);
            else addr = ((n->ppuctrl & 0x08) ? 0x1000 : 0) + tile * 16 + row;
            uint8_t lo = ppu_read(n, addr), hi = ppu_read(n, addr + 8);
            for (int b = 0; b < 8; b++) {
                int bit = (attr & 0x40) ? b : 7 - b;
                uint8_t c = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                int px = x + b;
                if (px > 255 || !c) continue;
                if (i == 0) sp0[px] = 1;
                if (sp[px]) continue;                        /* lower OAM index wins */
                sp[px] = c; sppal[px] = attr & 3; spbehind[px] = (attr >> 5) & 1; spi[px] = (uint8_t)i;
            }
        }
        if (!(n->ppumask & 0x04)) for (int i = 0; i < 8; i++) sp[i] = sp0[i] = 0;
    }
    uint8_t backdrop = ppu_read(n, 0x3F00);
    for (int x = 0; x < 256; x++) {
        uint8_t color = backdrop;
        int b = bg[x], s = sp[x];
        if (s && b && sp0[x] && x != 255 && show_bg && show_sp) n->ppustatus |= 0x40;
        n->line_sprite[x] = s && (!b || !spbehind[x]);
        ppu_line_oam[x] = n->line_sprite[x] ? spi[x] : 0xFF;
        if (s && (!b || !spbehind[x])) color = ppu_read(n, 0x3F10 + sppal[x] * 4 + s);
        else if (b) color = ppu_read(n, 0x3F00 + bgpal[x] * 4 + b);
        out[x] = nes_palette_rgb[color & 0x3F];
    }
}

/* ------------------------------------------------------------------ frame loop */
/* NTSC timing: 262 scanlines of 341 PPU dots, 3 dots per CPU cycle. The timeline is absolute (dot_base counts
 * from power-on), so instructions that run past a line or frame end do not shift later frames. */
#define DOTS_PER_LINE    341
#define LINES_PER_FRAME  262
#define VISIBLE_LINES    240
#define VBLANK_LINE      241
#define PRERENDER_LINE   261

int nes_overclock_lines, apu_frozen;

static uint64_t cycle_at(uint64_t d0, uint64_t line, uint64_t dot) { return (d0 + line * DOTS_PER_LINE + dot) / 3; }

static void clock_mmc3_irq(NES *n) {                 /* MMC3 scanline counter, once per rendered line */
    if (n->irq_counter == 0 || n->irq_reload) { n->irq_counter = n->irq_latch; n->irq_reload = 0; }
    else n->irq_counter--;
    if (n->irq_counter == 0 && n->irq_enabled) n->irq_pending = 1;
}

static void render_visible_line(NES *n, int line) {
    int rendering = n->ppumask & 0x18;
    if (rendering) n->v = (n->v & ~0x041F) | (n->t & 0x041F);     /* horizontal copy */
    n->line_scroll_x[line] = (uint16_t)(((n->v & 0x400) ? 256 : 0) + ((n->v & 0x1F) << 3) + n->fine_x);
    if (rendering) ppu_render_line(n, line);
    else for (int x = 0; x < 256; x++) n->framebuffer[line * 256 + x] = nes_palette_rgb[ppu_read(n, 0x3F00) & 0x3F];
    if (n->ws_fb) ws_render_line(n, line);
    else if (rendering && !n->is_shadow && ws_fix_vscroll_on()) ws_fix_line(n, line);
    /* margin sprites right after the last visible line: the objects that built the sprites the PPU just
     * showed. (After the frame the NMI has already copied the next frame's sprites.) */
    if (n->ws_fb && line == VISIBLE_LINES - 1) ws_render_objects(n, n->ws_fb, n->ws_margin);
    if (rendering) { incr_y(n); clock_mmc3_irq(n); }
}

static void start_vblank(NES *n) {
    n->ppustatus |= 0x80;
    if (n->ppuctrl & 0x80) n->nmi_pending = 1;
}

static void prerender_line(NES *n, uint64_t d0) {
    n->ppustatus &= ~0xE0;
    /* the vertical scroll is copied at dots 280-304 of the pre-render line: scroll writes made earlier in this
     * line (the game's NMI often ends here on busy frames) must count */
    cpu_run_until(n, cycle_at(d0, PRERENDER_LINE, 280));
    if (n->ppumask & 0x18) n->v = (n->v & 0x041F) | (n->t & 0x7BE0);      /* vertical copy */
}

/* Overclock: extra CPU time after the last visible line, before vblank. The timeline moves on by that many
 * lines; the APU is held still and skips that time, so audio keeps its speed. Returns the new frame start. */
static uint64_t run_overclock_lines(NES *n, uint64_t d0) {
    apu_run(&n->apu, n->cycles);
    apu_frozen = 1;
    d0 += (uint64_t)nes_overclock_lines * DOTS_PER_LINE;
    n->nmi_cycle = cycle_at(d0, VBLANK_LINE, 0);
    cpu_run_until(n, cycle_at(d0, VISIBLE_LINES, 0));
    apu_frozen = 0;
    n->apu.cpu_cycle = n->cycles;
    return d0;
}

void nes_run_frame(NES *n) {
    uint64_t d0 = n->dot_base;
    opt_frame(n);                                   /* gameplay options: the two-digit lives HUD (ws_hooks.c) */
    n->apu.buf_len = 0;
    for (int line = 0; line < LINES_PER_FRAME; line++) {
        /* bounds used by hand-written routines to decide whether running atomically is safe */
        n->nmi_cycle = line < VBLANK_LINE ? cycle_at(d0, VBLANK_LINE, 0) : cycle_at(d0, LINES_PER_FRAME + VBLANK_LINE, 0);
        n->io_safe_cycle = (line >= VBLANK_LINE && line < PRERENDER_LINE) ? cycle_at(d0, PRERENDER_LINE, 0) : 0;
        if (line < VISIBLE_LINES) render_visible_line(n, line);
        else if (line == VBLANK_LINE) start_vblank(n);
        else if (line == PRERENDER_LINE) prerender_line(n, d0);
        if (line == VISIBLE_LINES && nes_overclock_lines > 0) d0 = run_overclock_lines(n, d0);
        cpu_run_until(n, cycle_at(d0, (uint64_t)line + 1, 0));
        apu_run(&n->apu, n->cycles);
    }
    n->dot_base = d0 + (uint64_t)LINES_PER_FRAME * DOTS_PER_LINE;
    n->frame++;
}

void ppu_write_ppm(NES *n, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n256 240\n255\n");
    for (int i = 0; i < 256 * 240; i++) {
        uint32_t c = n->framebuffer[i];
        uint8_t rgb[3] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

uint32_t nes_ram_hash(NES *n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 0x800; i++) { h ^= n->ram[i]; h *= 16777619u; }
    return h;
}

/* Hash of RAM without the dead part of the stack ($0100..$0100+S, below the stack pointer), which only
 * holds leftovers of earlier pushes. Used to compare the two cores at NMI entry. */
uint32_t nes_live_ram_hash(NES *n) {
    uint8_t r[0x800];
    for (int i = 0; i < 0x800; i++) r[i] = n->ram[i];
    /* interrupt frames (P, PCL, PCH) whose return address is the main idle loop ($E0B5-$E0CD):
     * which of its 3 instructions was interrupted is timing jitter, not behaviour -> canonicalize */
    for (int i = 0x103 + n->s; i <= 0x1FF; i++)
        if (r[i] == 0xE0 && r[i - 1] >= 0xB5 && r[i - 1] <= 0xCD && i - 2 > 0x100 + n->s) { r[i - 1] = 0xB5; r[i - 2] = 0; }
    uint32_t h = 2166136261u;
    for (int i = 0; i < 0x800; i++) {
        if (i >= 0x100 && i <= 0x100 + n->s) continue;
        h ^= r[i]; h *= 16777619u;
    }
    return h;
}

/* ------------------------------------------------------------------ save states
 * The machine state is the NES struct minus the ROM pointers, framebuffer and audio buffer. */
#define STATE_MAGIC 0x31534941u   /* "AIS1" */
/* the cartridge's internal title in the last PRG bank ($FFE0), as on every copy of the game */
int nes_is_expected_game(NES *n) {
    if (n->prg_size < 0x2000) return 0;
    return !memcmp(n->prg + n->prg_size - 0x20, "ADVENTURE ISLE 2", 16);
}
int rom_path_recall(const char *ini, char *out, int size) {
    FILE *f = fopen(ini, "r");
    if (!f) return 0;
    char line[1100]; int ok = 0;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "rom=", 4)) {
            line[strcspn(line, "\r\n")] = 0;
            snprintf(out, (size_t)size, "%s", line + 4); ok = out[0] != 0;
        }
    fclose(f);
    return ok;
}
void rom_path_remember(const char *ini, const char *rom) {
    FILE *f = fopen(ini, "w");
    if (f) { fprintf(f, "rom=%s\n", rom); fclose(f); }
}

/* Written to <path>.tmp, forced to the disk, then renamed over <path>: a crash or a power cut leaves either the
 * old file or the new one, never a half-written one (the session file depends on this). */
int nes_save_state_ex(NES *n, const char *path, const void *head, size_t head_len) {
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    static NES copy;
    copy = *n;
    copy.prg = NULL; copy.chr = NULL; copy.apu.buf_len = 0;
    uint32_t magic = STATE_MAGIC, size = sizeof copy;
    int ok = (!head_len || fwrite(head, head_len, 1, f) == 1)
             && fwrite(&magic, 4, 1, f) == 1 && fwrite(&size, 4, 1, f) == 1 && fwrite(&copy, sizeof copy, 1, f) == 1
             && fflush(f) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(f)) == 0;
#else
    ok = ok && fsync(fileno(f)) == 0;
#endif
    if (fclose(f) != 0) ok = 0;
#ifdef _WIN32
    ok = ok && MoveFileExA(tmp, path, 0x1 | 0x8);    /* MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH */
#else
    ok = ok && rename(tmp, path) == 0;
#endif
    if (!ok) { remove(tmp); return -1; }
    return 0;
}
int nes_save_state(NES *n, const char *path) { return nes_save_state_ex(n, path, NULL, 0); }
size_t nes_state_file_size(void) { return 8 + sizeof(NES); }
/* Snapshots for rewind: the machine (without the APU's sample buffer) and the widescreen state, not the
 * picture or the per-line render data, which the next frame rewrites. */
#define SNAP_A_END   (offsetof(NES, apu) + offsetof(APU, buf))
#define SNAP_B_START (offsetof(NES, apu) + offsetof(APU, buf_len))
#define SNAP_B_END   offsetof(NES, framebuffer)
#define SNAP_C_START offsetof(NES, ws_margin)
size_t nes_snapshot_size(void) {
    return SNAP_A_END + (SNAP_B_END - SNAP_B_START) + (sizeof(NES) - SNAP_C_START);
}
void nes_snapshot(const NES *n, uint8_t *out) {
    const uint8_t *p = (const uint8_t *)n;
    memcpy(out, p, SNAP_A_END); out += SNAP_A_END;
    memcpy(out, p + SNAP_B_START, SNAP_B_END - SNAP_B_START); out += SNAP_B_END - SNAP_B_START;
    memcpy(out, p + SNAP_C_START, sizeof(NES) - SNAP_C_START);
}
void nes_restore(NES *n, const uint8_t *in) {
    /* what belongs to this session, not to the snapshot */
    uint8_t *prg = n->prg, *chr = n->chr; size_t prg_size = n->prg_size, chr_size = n->chr_size;
    uint8_t no_limit = n->opt_no_sprite_limit; int margin = n->ws_margin; uint32_t *ws_fb = n->ws_fb;
    uint8_t *p = (uint8_t *)n;
    memcpy(p, in, SNAP_A_END); in += SNAP_A_END;
    memcpy(p + SNAP_B_START, in, SNAP_B_END - SNAP_B_START); in += SNAP_B_END - SNAP_B_START;
    memcpy(p + SNAP_C_START, in, sizeof(NES) - SNAP_C_START);
    n->prg = prg; n->chr = chr; n->prg_size = prg_size; n->chr_size = chr_size;
    n->opt_no_sprite_limit = no_limit; n->ws_margin = margin; n->ws_fb = ws_fb;
    n->apu.buf_len = 0;
}

int nes_load_state(NES *n, const char *path) { return nes_load_state_at(n, path, 0); }
int nes_load_state_at(NES *n, const char *path, long offset) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint32_t magic = 0, size = 0;
    static NES tmp;
    if (fseek(f, offset, SEEK_SET) != 0 || fread(&magic, 4, 1, f) != 1 || fread(&size, 4, 1, f) != 1 || magic != STATE_MAGIC || size != sizeof tmp
        || fread(&tmp, sizeof tmp, 1, f) != 1) { fclose(f); return -1; }
    fclose(f);
    tmp.prg = n->prg; tmp.prg_size = n->prg_size; tmp.chr = n->chr; tmp.chr_size = n->chr_size;
    tmp.opt_no_sprite_limit = n->opt_no_sprite_limit;
    tmp.ws_margin = n->ws_margin; tmp.ws_fb = n->ws_fb;
    *n = tmp;
    return 0;
}

/* Widescreen (port option, off by default): draws extra columns left and right of the NES picture.
 *
 * The NES only holds the 256-pixel view in its nametables, so the side margins are rendered by the port
 * straight from the level data, using the game's camera ($B2/$B3 x, $B4/$B5 y) and the same map lookup
 * as the game's own GetMapBlockAt ($D8F4/$D767/$D85D/$D6E4): map -> screen id -> 32x32 block -> tile.
 * Palettes and pattern tables come from the live PPU/MMC3 state, so colours and tile banks match.
 * Only lines showing the playfield get margins (the status bar keeps black edges).
 * ws_selftest() renders the normal 256-pixel area the same way and reports how much of it matches the
 * real PPU picture - a check that the coordinate mapping is right. */
#include "nes.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

uint8_t ppu_peek(NES *n, uint16_t addr);

static const uint8_t *R;                                      /* RAM image used for the lookup */
static uint8_t lvl(NES *n, uint16_t addr) {                  /* level data bank ($C8) at $8000-$9FFF */
    return n->prg[(size_t)R[0xC8] * 8192 + (addr & 0x1FFF)];
}
static uint16_t ptr(NES *n, uint8_t zp) { (void)n; return (uint16_t)(R[zp] | (R[zp + 1] << 8)); }
static uint8_t rom_e(NES *n, uint16_t addr) {                /* fixed bank E ($C000-$DFFF) */
    return n->prg[n->prg_size - 2 * 8192 + (addr - 0xC000)];
}

/* background palette entry (0-31, $3F00 + entry) at screen position (sx, sy), sx may lie outside 0..255.
 * Returns -1 outside the map. */
static int map_pal(NES *n, int sx, int sy) {
    uint16_t x16 = (uint16_t)((R[0xB2] | (R[0xB3] << 8)) + sx);
    /* vertical: the display runs in 240-line screens (camera = screen row $B5, line $B4 within it);
     * the map stores 256-line screens whose last 16 lines are never shown */
    int32_t y240 = R[0xB5] * 240 + R[0xB4] + sy;
    if (y240 < 0) y240 = 0;
    uint16_t y16 = (uint16_t)((y240 / 240) * 256 + y240 % 240);
    uint8_t width = (uint8_t)(R[0x8E] + 1), height = (uint8_t)(R[0x8F] + 1);
    /* left/right of the level (its start and end, single-screen rooms): black, like the game never shows it.
     * Vertically the display's 240-line screens can overhang the map's 256-line screens by a few lines:
     * those repeat the edge row instead of leaving a black band */
    int32_t xw = (int16_t)x16, yw = (int16_t)y16;
    int32_t xmax = width * 256 - 1, ymax = height * 256 - 1;
    if (xw < 0 || xw > xmax) return -1;
    if (yw < 0) yw = 0; if (yw > ymax) yw = ymax;
    if ((yw & 0xFF) >= 240) yw = (yw & ~0xFF) + 239;
    x16 = (uint16_t)xw; y16 = (uint16_t)yw;
    uint16_t tcol = x16 >> 3, trow = y16 >> 3;
    uint8_t bcol = (uint8_t)(tcol >> 2), brow = (uint8_t)(trow >> 2);          /* 32-pixel blocks */
    uint8_t scol = bcol >> 3, srow = brow >> 3;                                 /* screens */
    if (scol >= width || srow >= height) return -1;
    if (16 * srow + width >= 0x80) return -1;                                   /* beyond MapRowTable */
    uint8_t idx = (uint8_t)(rom_e(n, (uint16_t)(0xD7DD + 16 * srow + width)) + scol);
    uint8_t screen = lvl(n, (uint16_t)(ptr(n, 0xB6) + idx));
    uint8_t block = lvl(n, (uint16_t)(ptr(n, 0x92) + screen * 64 + (bcol & 7) + (brow & 7) * 8));
    uint8_t in_block = (uint8_t)((tcol & 3) + (trow & 3) * 4);
    uint8_t tile = lvl(n, (uint16_t)(ptr(n, 0xC6) + block * 16 + in_block));
    uint8_t attr = lvl(n, (uint16_t)(ptr(n, 0xC2) + block));
    int quad = ((trow & 3) >= 2 ? 2 : 0) + ((tcol & 3) >= 2 ? 1 : 0);
    uint8_t pal = (attr >> (quad * 2)) & 3;
    uint16_t base = (n->ppuctrl & 0x10) ? 0x1000 : 0;
    int fy = y16 & 7, fx = x16 & 7;
    uint8_t lo = ppu_peek(n, (uint16_t)(base + tile * 16 + fy)), hi = ppu_peek(n, (uint16_t)(base + tile * 16 + fy + 8));
    int c = ((lo >> (7 - fx)) & 1) | (((hi >> (7 - fx)) & 1) << 1);
    return c ? pal * 4 + c : 0;
}
static int map_pixel(NES *n, int sx, int sy) {               /* the same as an NES colour, -1 outside the map */
    int e = map_pal(n, sx, sy);
    return e < 0 ? -1 : ppu_peek(n, (uint16_t)(0x3F00 + e)) & 0x3F;
}

/* Palette entries of the margins as last drawn during gameplay (0xFF = black), per line: when the game leaves
 * the level (door, bonus room, stage end, back to the map) it switches $D2 to the destination before fading
 * out, so the margins can't be drawn from the map any more; they are drawn from these with the live palette
 * instead and fade out together with the middle. */
static uint8_t frozen[240][256];
static uint8_t frozen_mid[240][256];                         /* edge-repaired pixels of the middle (0xFF = none) */

static int nt_y(NES *n) {                                   /* PPU vertical position of the line being drawn */
    return ((n->v >> 5) & 31) * 8 + ((n->v >> 12) & 7) + ((n->v & 0x800) ? 240 : 0);
}

static int in_stage(NES *n) {                                /* gameplay with a level loaded */
    if (!R) R = n->ram;
    /* also during the fade ($70 = $0A) out of / back into the same level, e.g. after the player dies */
    int level = R[0x70] == 2 || (R[0x70] == 0x0A && n->ws_level_ok && R[0xD2] == n->ws_level_area);
    return level && R[0xD2] < 0x60 && (n->ppumask & 0x08);
}

/* A line shows the playfield when the PPU's horizontal scroll at that line is within a few pixels of the
 * camera (the game sets the scroll for the frame before it moves the camera). *dx receives the offset,
 * so the margins line up with what the PPU actually shows on that line. */
static int playfield_line_dx(NES *n, int line, int *dx) {
    int cam = (R[0xB2] | (R[0xB3] << 8)) & 0x1FF;
    int d = ((n->line_scroll_x[line] - cam + 256) & 511) - 256;
    *dx = d;
    return d >= -64 && d <= 64;
}

extern const uint32_t nes_palette_rgb[64];

long long ws_check_same, ws_check_total; int ws_check;
long long ws_col_bad[256], ws_col_n[256];   /* per-column self-check misses (debugging) */

/* Called by the frame loop right after the PPU drew 'line' (n->v is still that line's address):
 * the margins use the scroll the PPU used for this line, so they cannot tear against the middle. */
void ws_render_line(NES *n, int line) {
    int margin = n->ws_margin, w = 256 + 2 * margin;
    uint32_t *row = n->ws_fb + line * w;
    memcpy(row + margin, &n->framebuffer[line * 256], 256 * 4);
    /* The camera and map pointers come from the RAM snapshot taken at the last OAM DMA, i.e. at the start
     * of the NMI that set this frame's scroll from that very camera ($B2/$B4, nametable select from the
     * PPUCTRL shadow $60). Live RAM is already moving on while the PPU draws the frame. */
    R = n->ws_snap;
    int dx = 0, dy = 0;
    int pf = in_stage(n) && playfield_line_dx(n, line, &dx);
    if (pf) {   /* vertical: where the camera puts this line vs. where the PPU actually is */
        int expect = (R[0xB4] + ((R[0xB5] & 1) ? 240 : 0) + line) % 480;
        dy = ((nt_y(n) - expect + 480 + 240) % 480) - 240;
        if (dy < -16 || dy > 16) dy = 0;
    }
    /* where the game locks the camera ($C0: bits $0A stop scrolling left, $05 right, as in the camera code at
     * bank D $A790) the player stops at the screen edge: that margin shows nothing the player can reach, so it
     * stays black instead of looking like an invisible wall with scenery behind it */
    int lock_left = n->ws_lock_left, lock_right = n->ws_lock_right;
    /* sections: the camera can't go back past the start of the current section (hw_ws_SectionHook), so
     * the map behind it is black, sliding in with the scenery instead of switching on when the lock engages */
    int cam = R[0xB2] | (R[0xB3] << 8), x_lock = n->ws_black_edge;
    if (!in_stage(n) && R[0x70] == 0x0A && n->ws_level_ok && (n->ppumask & 0x08) && margin <= 128) {
        for (int x = 0; x < 2 * margin; x++) {            /* fading out of the level: the last margins */
            uint8_t e = frozen[line][x];
            row[x < margin ? x : x + 256] = e == 0xFF ? 0 : nes_palette_rgb[ppu_peek(n, (uint16_t)(0x3F00 + e)) & 0x3F];
        }
        /* the middle keeps its edge repair too: the stale rows/columns the PPU shows don't change during the fade */
        for (int x = 0; x < 256; x++) {
            uint8_t e = frozen_mid[line][x];
            if (e != 0xFF && !n->line_sprite[x]) row[margin + x] = nes_palette_rgb[ppu_peek(n, (uint16_t)(0x3F00 + e)) & 0x3F];
        }
        return;
    }
    int live = in_stage(n);
    for (int x = 0; x < margin; x++) {
        int behind = cam + x - margin + dx < x_lock;
        int l = pf && !lock_left && !behind ? map_pal(n, x - margin + dx, line + dy) : -1;
        int r = pf && !lock_right ? map_pal(n, 256 + x + dx, line + dy) : -1;
        row[x] = l < 0 ? 0 : nes_palette_rgb[ppu_peek(n, (uint16_t)(0x3F00 + l)) & 0x3F];
        row[margin + 256 + x] = r < 0 ? 0 : nes_palette_rgb[ppu_peek(n, (uint16_t)(0x3F00 + r)) & 0x3F];
        if (live && margin <= 128) { frozen[line][x] = (uint8_t)l; frozen[line][margin + x] = (uint8_t)r; }
    }
    if (live) memset(frozen_mid[line], 0xFF, 256);
    if (pf) {
        /* Edge repair. The NES shows a few pixels the game has not finished drawing yet: with a fine scroll the
         * last 1-7 columns come from the tile column being streamed in, the left 8 pixels may be blanked, and
         * in vertical areas the rows at the top/bottom are being rewritten (tiles and palette attributes).
         * Normally they sit at the edge of the TV picture; next to a correct margin they show up as a seam, so
         * background pixels there (never sprite pixels) are taken from the map like the margins. */
        int fx = n->line_scroll_x[line] & 7;
        /* any area where the camera has moved vertically (many stages do without the vertical-area flag $7D) */
        int vertical = R[0x7D] == 1 || n->ws_vscroll;
        int edge_rows = vertical && (line < 40 || line >= 216);
        for (int x = 0; x < 256; x++) {
            int fix = edge_rows || (fx && x >= 256 - fx) || (x < 8 && !(n->ppumask & 0x02));
            if (!fix || n->line_sprite[x]) continue;
            int e = map_pal(n, x + dx, line + dy);
            if (e < 0) continue;
            row[margin + x] = nes_palette_rgb[ppu_peek(n, (uint16_t)(0x3F00 + e)) & 0x3F];
            frozen_mid[line][x] = (uint8_t)e;
        }
    }
    if (pf && ws_check) {        /* self-check: the same lookup must reproduce the middle the PPU drew */
        for (int x = 0; x < 256; x += 1) {
            int c = map_pixel(n, x + dx, line + dy);
            if (c < 0) continue;
            ws_check_total++;
            if (nes_palette_rgb[c] == n->framebuffer[line * 256 + x]) ws_check_same++;
            else ws_col_bad[x]++;
            ws_col_n[x]++;
        }
    }
}

void ws_render(NES *n, uint32_t *out, int margin) {
    R = n->ram;
    int w = 256 + 2 * margin;
    int stage = in_stage(n);
    for (int y = 0; y < 240; y++) {
        uint32_t *row = out + y * w;
        memcpy(row + margin, &n->framebuffer[y * 256], 256 * 4);
        int dx = 0;
        int pf = stage && playfield_line_dx(n, y, &dx);
        for (int x = 0; x < margin; x++) {
            int l = pf ? map_pixel(n, x - margin + dx, y) : -1, r = pf ? map_pixel(n, 256 + x + dx, y) : -1;
            row[x] = l < 0 ? 0 : nes_palette_rgb[l];
            row[margin + 256 + x] = r < 0 ? 0 : nes_palette_rgb[r];
        }
    }
}

/* per mille of sampled playfield pixels (since the last call) where the margin renderer's map lookup
 * reproduces the PPU picture; -1 if nothing was sampled. Needs ws_check = 1. */
int ws_selftest(NES *n) {
    (void)n;
    int r = ws_check_total ? (int)(ws_check_same * 1000 / ws_check_total) : -1;   /* 64-bit counters */
    ws_check_same = ws_check_total = 0;
    return r;
}

/* ---- objects in the margins --------------------------------------------------------------------------
 * The game's sprite builder ($E68B) skips objects whose screen X is outside 0..255 (high byte $0590 != 0).
 * Here they are drawn into the margins from the object tables with the same metasprite data (bank 6):
 * frame $0630 -> table $8006 (< $80), $8008 ($80-$BF) or the area's frame set ($32, frames >= $C0);
 * each piece: Y (bit 0 = reuse the previous attribute, Y = signed byte / 2), tile (8x16), [attribute], X. */
int ws_spawn_extra;            /* extra spawn distance in pixels used by hw_ObjectSpawner (0 = original) */

static uint8_t b6(NES *n, uint16_t a) { return n->prg[(size_t)6 * 8192 + (a & 0x1FFF)]; }
static uint16_t b6w(NES *n, uint16_t a) { return (uint16_t)(b6(n, a) | (b6(n, (uint16_t)(a + 1)) << 8)); }

static void draw_object(NES *n, const struct WsObj *o, uint32_t *out, int w, int margin) {
    uint32_t backdrop = nes_palette_rgb[ppu_peek(n, 0x3F00) & 0x3F];
    int clip_left = !(n->ppumask & 0x04);                    /* PPU hides sprites in the left 8 pixels */
    uint8_t frame = o->frame;
    uint16_t tbl;
    if (frame < 0x80) tbl = b6w(n, 0x8006);
    else if (frame < 0xC0) tbl = b6w(n, 0x8008);
    else {
        static const uint16_t sets[6] = { 0x8014, 0x800A, 0x800C, 0x800E, 0x8010, 0x8012 };
        uint8_t fs = o->frameset;
        tbl = b6w(n, fs >= 1 && fs <= 5 ? sets[fs] : 0x8014);
    }
    uint8_t idx = (uint8_t)(frame >= 0xC0 ? frame - 0x40 : frame);
    uint16_t p = b6w(n, (uint16_t)(tbl + (uint8_t)(idx * 2)));
    if (p < 0x8000 || p >= 0xA000) return;
    int count = b6(n, p++);
    if (count == 0 || count > 40) return;
    int ox = o->x, oy = o->y;
    uint8_t attr = 0;
    for (int k = 0; k < count; k++) {
        uint8_t yb = b6(n, p++), tile = b6(n, p++);
        if (!(yb & 1)) attr = (uint8_t)(b6(n, p++) | ((o->flags & 4) << 3));
        int xo = (int8_t)b6(n, p++), yo = ((int8_t)yb) >> 1;
        int sx = ox + xo, sy = oy + yo + 1;
        for (int half = 0; half < 2; half++) {
            int t = (tile & 0xFE) | half;
            if (attr & 0x80) t = (tile & 0xFE) | (1 - half);
            uint16_t base = (tile & 1) ? 0x1000 : 0;
            for (int r = 0; r < 8; r++) {
                int py = sy + half * 8 + r;
                if (py < 0 || py >= 240) continue;
                int fr = (attr & 0x80) ? 7 - r : r;
                uint8_t lo = ppu_peek(n, (uint16_t)(base + (t & 0xFE) * 16 + (t & 1) * 16 + fr));
                uint8_t hi = ppu_peek(n, (uint16_t)(base + (t & 0xFE) * 16 + (t & 1) * 16 + fr + 8));
                for (int c = 0; c < 8; c++) {
                    int px = sx + c;
                    /* inside the normal screen the PPU drew the piece, except a piece starting left of x = 0
                     * (an 8-pixel sprite cannot be placed there, so the game drops it whole) and the left 8
                     * pixels when the PPU blanks them */
                    if (px >= 0 && px < 256 && !(sx < 0) && !(px < 8 && clip_left)) continue;
                    int ix = px + margin;
                    if (ix < 0 || ix >= w) continue;
                    int bit = (attr & 0x40) ? c : 7 - c;
                    int v = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                    if (!v) continue;
                    if ((attr & 0x20) && out[py * w + ix] != backdrop) continue;   /* behind the background */
                    out[py * w + ix] = nes_palette_rgb[ppu_peek(n, (uint16_t)(0x3F10 + (attr & 3) * 4 + v)) & 0x3F];
                    if (margin <= 128 && (px < 0 || px >= 256))
                        frozen[py][px < 0 ? ix : ix - 256] = (uint8_t)(0x10 + (attr & 3) * 4 + v);
                }
            }
        }
    }
}

/* Sprites in the margins, from the RAM snapshot taken at the last OAM DMA: the sprites the PPU shows this
 * frame were built from exactly that state, so objects crossing the screen edge stay in one piece. */
void ws_render_objects(NES *n, uint32_t *out, int margin) {
    if (!in_stage(n)) return;
    int w = 256 + 2 * margin;
    for (int slot = 15; slot >= 1; slot--) {
        /* the objects as the game drew them into the sprites the PPU shows this frame (hw_ws_DrawHook) */
        const struct WsObj *o = &n->ws_obj_shown[slot];
        if (!o->drawn) continue;
        if ((o->flags & 0x03) != 0x03) continue;               /* active and visible, like the game ($E68B) */
        if ((uint16_t)o->x >> 8 == 0xFE) continue;             /* the game skips these too */
        if (o->x < -margin - 128 || o->x > 256 + margin + 128) continue;
        draw_object(n, o, out, w, margin);
    }
}

/* Scroll locks for the margins, updated at each snapshot. The game clears the lock bits and sets them again every
 * frame (bank B $AAB4); on a lag frame the snapshot can fall between the two writes and see "unlocked" for one
 * frame, which made the black margin flash. So a lock stays on until the camera actually moves. */
void ws_update_locks(NES *n) {
    const uint8_t *s = n->ws_snap;
    /* which level is loaded (for the fade after dying), and whether its camera ever moved vertically */
    uint16_t cam_y = (uint16_t)(s[0xB4] | (s[0xB5] << 8));
    if (s[0x70] == 2 && s[0xD2] < 0x60) {
        if (!n->ws_level_ok || n->ws_level_area != s[0xD2]) { n->ws_level_area = s[0xD2]; n->ws_vscroll = 0; n->ws_first_cam_y = cam_y; }
        n->ws_level_ok = 1;
        if (cam_y != n->ws_first_cam_y) n->ws_vscroll = 1;
    } else if (s[0x70] != 0x0A) n->ws_level_ok = 0;              /* map, title, menus: no level */
    uint16_t cam = (uint16_t)(s[0xB2] | (s[0xB3] << 8));
    int moved = cam != n->ws_lock_cam;
    /* bit 1 is the section lock set by $AAB4, which the section logic below handles (black only once the
     * scenery left the view); bit 3 is a permanent lock (rooms set $C0 = $CA/$CF) */
    int sections = n->ws_sec_valid && n->ws_sec_area == s[0xD2];
    n->ws_lock_left = (s[0xC0] & (sections ? 0x08 : 0x0A)) || (n->ws_lock_left && !moved);
    n->ws_lock_right = (s[0xC0] & 0x05) || (n->ws_lock_right && !moved);
    if (s[0x70] != 2) n->ws_lock_left = n->ws_lock_right = 0;     /* not in a stage */
    n->ws_lock_cam = cam;
    /* Section walls: the camera can't scroll back past the start of the current section. Scenery behind it
     * turns black only once it has scrolled out of the left margin (so nothing disappears while it is still on
     * view): the black edge follows the margin's left edge up to the section start, and stays there. */
    int32_t sec_x = -1000000, sec = -1;
    if (n->ws_sec_valid && n->ws_sec_area == s[0xD2])
        for (int k = cam >> 8; k >= 0; k--)
            if ((k & n->ws_sec_mask) == n->ws_sec_val) { sec = k; sec_x = k * 256 + 8; if (cam < sec_x) sec_x = cam; break; }
    int32_t view_left = cam - n->ws_margin;
    if (sec != n->ws_black_sec) { n->ws_black_sec = sec; n->ws_black_edge = view_left < sec_x ? view_left : sec_x; }
    else if (view_left > n->ws_black_edge) n->ws_black_edge = view_left;
    if (n->ws_black_edge > sec_x) n->ws_black_edge = sec_x;
}

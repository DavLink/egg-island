/* Widescreen (port option, off by default): draws extra columns left and right of the NES picture.
 *
 * The NES only holds the 256-pixel view in its nametables, so the side margins are rendered by the port
 * straight from the level data, using the game's camera and the same map lookup as the game's own
 * GetMapBlockAt ($D8F4/$D767/$D85D/$D6E4): map -> screen id -> 32x32 block -> tile.
 * Palettes and pattern tables come from the live PPU/MMC3 state, so colours and tile banks match.
 * Only lines showing the playfield get margins (the status bar keeps black edges).
 *
 *   ws_render_line     margins of one line, right after the PPU drew it (no tearing against the middle)
 *   ws_render_objects  objects outside the 256-pixel screen, after the last visible line
 *   ws_update_locks    camera locks, section walls and level tracking, at each OAM DMA snapshot
 *   ws_selftest        how much of the middle the same lookup reproduces (checks the coordinate mapping) */
#include "nes.h"
#include "game_ram.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

uint8_t ppu_peek(NES *n, uint16_t addr);
extern const uint32_t nes_palette_rgb[64];

#define PALETTE_BASE  0x3F00
#define NO_ENTRY      0xFF            /* "black" in the palette-entry buffers */

/* level data pointers and sizes in RAM (zero page), and the map row table in the fixed bank E */
#define RAM_MAP_W        0x8E         /* map width - 1, in screens */
#define RAM_MAP_H        0x8F         /* map height - 1, in screens */
#define RAM_MAP_SCREENS  0xB6         /* -> screen ids of the map */
#define RAM_SCREEN_BLKS  0x92         /* -> 8x8 blocks (32x32 pixels) of each screen */
#define RAM_BLOCK_TILES  0xC6         /* -> 4x4 tiles of each block */
#define RAM_BLOCK_ATTRS  0xC2         /* -> palette attribute byte of each block */
#define ROM_MAP_ROWS     0xD7DD       /* MapRowTable: first map index of each screen row, by map width */

static const uint8_t *R;                                  /* RAM image used for the lookup (the snapshot) */

static uint8_t lvl(NES *n, uint16_t addr) {              /* level data bank at $8000-$9FFF */
    return n->prg[(size_t)R[RAM_LEVEL_BANK] * 8192 + (addr & 0x1FFF)];
}
static uint16_t zp_ptr(uint8_t zp) { return ram_word(R, zp); }
static uint8_t rom_e(NES *n, uint16_t addr) {            /* fixed bank E ($C000-$DFFF) */
    return n->prg[n->prg_size - 2 * 8192 + (addr - 0xC000)];
}
static uint32_t pal_rgb(NES *n, int entry) {             /* palette entry (0-31) -> RGB with the live palette */
    return nes_palette_rgb[ppu_peek(n, (uint16_t)(PALETTE_BASE + entry)) & 0x3F];
}

/* ---- map lookup ------------------------------------------------------------------------------------- */

/* Background palette entry (0-31) at screen position (sx, sy); sx may lie outside 0..255.
 * Returns -1 outside the map. */
static int map_pal(NES *n, int sx, int sy) {
    uint16_t x16 = (uint16_t)(ram_cam_x(R) + sx);
    /* vertical: the display runs in 240-line screens (camera = screen row, line within it);
     * the map stores 256-line screens whose last 16 lines are never shown */
    int32_t y240 = R[RAM_CAM_Y + 1] * 240 + R[RAM_CAM_Y] + sy;
    if (y240 < 0) y240 = 0;
    uint16_t y16 = (uint16_t)((y240 / 240) * 256 + y240 % 240);
    uint8_t width = (uint8_t)(R[RAM_MAP_W] + 1), height = (uint8_t)(R[RAM_MAP_H] + 1);
    /* Left/right of the level (its start and end, single-screen rooms): black, the game never shows it.
     * Vertically the display's 240-line screens can overhang the map's 256-line screens by a few lines:
     * those repeat the edge row instead of leaving a black band. */
    int32_t xw = (int16_t)x16, yw = (int16_t)y16;
    int32_t xmax = width * 256 - 1, ymax = height * 256 - 1;
    if (xw < 0 || xw > xmax) return -1;
    if (yw < 0) yw = 0;
    if (yw > ymax) yw = ymax;
    if ((yw & 0xFF) >= 240) yw = (yw & ~0xFF) + 239;
    x16 = (uint16_t)xw; y16 = (uint16_t)yw;

    uint16_t tcol = x16 >> 3, trow = y16 >> 3;                                  /* 8-pixel tiles */
    uint8_t bcol = (uint8_t)(tcol >> 2), brow = (uint8_t)(trow >> 2);           /* 32-pixel blocks */
    uint8_t scol = bcol >> 3, srow = brow >> 3;                                 /* screens */
    if (scol >= width || srow >= height) return -1;
    if (16 * srow + width >= 0x80) return -1;                                   /* beyond MapRowTable */
    uint8_t idx = (uint8_t)(rom_e(n, (uint16_t)(ROM_MAP_ROWS + 16 * srow + width)) + scol);
    uint8_t screen = lvl(n, (uint16_t)(zp_ptr(RAM_MAP_SCREENS) + idx));
    uint8_t block = lvl(n, (uint16_t)(zp_ptr(RAM_SCREEN_BLKS) + screen * 64 + (bcol & 7) + (brow & 7) * 8));
    uint8_t in_block = (uint8_t)((tcol & 3) + (trow & 3) * 4);
    uint8_t tile = lvl(n, (uint16_t)(zp_ptr(RAM_BLOCK_TILES) + block * 16 + in_block));
    uint8_t attr = lvl(n, (uint16_t)(zp_ptr(RAM_BLOCK_ATTRS) + block));
    int quad = ((trow & 3) >= 2 ? 2 : 0) + ((tcol & 3) >= 2 ? 1 : 0);           /* 16x16 quarter of the block */
    uint8_t pal = (attr >> (quad * 2)) & 3;

    uint16_t base = (n->ppuctrl & 0x10) ? 0x1000 : 0;                           /* background pattern table */
    int fy = y16 & 7, fx = x16 & 7;
    uint8_t lo = ppu_peek(n, (uint16_t)(base + tile * 16 + fy));
    uint8_t hi = ppu_peek(n, (uint16_t)(base + tile * 16 + fy + 8));
    int c = ((lo >> (7 - fx)) & 1) | (((hi >> (7 - fx)) & 1) << 1);
    return c ? pal * 4 + c : 0;
}
static int map_pixel(NES *n, int sx, int sy) {           /* the same as an NES colour, -1 outside the map */
    int e = map_pal(n, sx, sy);
    return e < 0 ? -1 : ppu_peek(n, (uint16_t)(PALETTE_BASE + e)) & 0x3F;
}

/* ---- per-line state ----------------------------------------------------------------------------------- */

/* Palette entries of the margins as last drawn during gameplay, per line. When the game leaves the level
 * (door, bonus room, stage end, back to the map) it switches the area to the destination before fading out,
 * so the margins can't be drawn from the map any more: they are drawn from these with the live palette instead
 * and fade out together with the middle. frozen_mid keeps the edge-repaired pixels of the middle the same way. */
static uint8_t frozen[240][256];          /* [line][0..margin-1] left margin, [margin..2*margin-1] right */
static uint8_t frozen_mid[240][256];

static int nt_y(NES *n) {                                /* PPU vertical position of the line being drawn */
    return ((n->v >> 5) & 31) * 8 + ((n->v >> 12) & 7) + ((n->v & 0x800) ? 240 : 0);
}

/* Boss arenas are shown as on the NES: the picture in the middle, black margins, the original spawn distance. */
static int boss_arena(const uint8_t *r) { return r[RAM_AREA] >= FIRST_BOSS_AREA && r[RAM_AREA] <= LAST_BOSS_AREA; }

static int in_stage(NES *n) {                            /* gameplay with a level loaded */
    if (!R) R = n->ram;
    if (boss_arena(R)) return 0;
    /* also during the fade out of / back into the same level, e.g. after the player dies */
    int level = R[RAM_STATE] == STATE_PLAY
             || (R[RAM_STATE] == STATE_FADE && n->ws_level_ok && R[RAM_AREA] == n->ws_level_area);
    return level && R[RAM_AREA] < FIRST_MAP_AREA && (n->ppumask & 0x08);
}

/* Fading out of the level the margins were drawn for (see frozen[]). */
static int leaving_level(NES *n) {
    return !in_stage(n) && !boss_arena(R) && R[RAM_STATE] == STATE_FADE && n->ws_level_ok && (n->ppumask & 0x08)
        && n->ws_margin <= 128;
}

/* A line shows the playfield when the PPU's horizontal scroll at that line is within a few pixels of the
 * camera (the game sets the scroll for the frame before it moves the camera). *dx receives the offset,
 * so the margins line up with what the PPU actually shows on that line. */
static int playfield_line_dx(NES *n, int line, int *dx) {
    int cam = ram_cam_x(R) & 0x1FF;
    int d = ((n->line_scroll_x[line] - cam + 256) & 511) - 256;
    *dx = d;
    return d >= -64 && d <= 64;
}

/* Vertical offset between where the camera puts this line and where the PPU actually is. */
static int line_dy(NES *n, int line) {
    int expect = (R[RAM_CAM_Y] + ((R[RAM_CAM_Y + 1] & 1) ? 240 : 0) + line) % 480;
    int dy = ((nt_y(n) - expect + 480 + 240) % 480) - 240;
    return dy < -16 || dy > 16 ? 0 : dy;
}

long long ws_check_same, ws_check_total; int ws_check;
long long ws_col_bad[256], ws_col_n[256];   /* per-column self-check misses (debugging) */

/* ---- one line ------------------------------------------------------------------------------------------ */

static void draw_frozen_line(NES *n, uint32_t *row, int line, int margin) {
    for (int x = 0; x < 2 * margin; x++) {
        uint8_t e = frozen[line][x];
        row[x < margin ? x : x + 256] = e == NO_ENTRY ? 0 : pal_rgb(n, e);
    }
    /* the stale rows/columns the PPU shows don't change during the fade: keep their repair too */
    for (int x = 0; x < 256; x++) {
        uint8_t e = frozen_mid[line][x];
        if (e != NO_ENTRY && !n->line_sprite[x]) row[margin + x] = pal_rgb(n, e);
    }
}

extern int ws_sec_armed;                               /* ws_hooks.c: the section wall the camera reached */
extern int ws_meter_from, ws_meter_to;                 /* ws_hooks.c: OAM entries of the energy meter */
void ws_meter_dma(NES *n);

/* View shift at a section wall: what lies behind the wall is black (the player can't go there), so instead of
 * showing it the whole wide picture slides left by up to the margin and the right margin shows that much more
 * of the map. The HUD (software sprites in OAM 1-16 and the energy meter) stays where it is. */
static int view_d;                                     /* of the frame being drawn (objects use it) */
static int32_t view_edge = -1000000;                   /* map X the view must not go left of (0 = no shift) */
static int view_on;
static int spawn_enabled;                              /* widescreen gameplay patches wanted (ws_enable / -X) */
static int16_t frozen_d[240];                          /* the shift of each line as last drawn in the level */

/* the shift for a line: from the scroll the PPU really used on it (cam + dx), so the picture can't jump by the
 * pixel or two the PPU lags behind the camera when it stops */
static int line_shift(NES *n, int cam, int dx, int margin) {
    int v = cam + dx, bl = 0, br = 0;                  /* black on the left / right of the view */
    /* behind a section wall, up to 8 px more than the margin: the camera halts anywhere in the 8 px before the
     * nominal wall, and the picture must not follow that last step (the NES picture's left 1-7 px go) */
    if (view_on) bl = view_edge - (v - margin);
    if (margin - v > bl) bl = margin - v;               /* left of the level start */
    if (n->ws_lock_left) bl = margin;
    int endx = (R[RAM_MAP_W] + 1) * 256;                /* right of the level end, or a camera locked on the right */
    br = v + 256 + margin - endx;
    if (n->ws_lock_right) br = margin;
    if (bl < 0) bl = 0;
    if (bl > margin + 8) bl = margin + 8;
    if (br < 0) br = 0;
    if (br > margin) br = margin;
    /* > 0 slides the picture left, < 0 right; black on both sides (one-screen rooms) cancels out, and as the black
     * grows on one side while the other is black (a boss arena scrolling to its locked end) it eases to 0 */
    return bl - br;
}

static int hud_sprite(uint8_t i) {
    return i != 0xFF && ((i >= 1 && i <= 16) || (i >= ws_meter_from && i < ws_meter_to));
}

static uint8_t frozen_fill[240][136];                  /* palette entries of the columns shift_line filled in */

/* leaving: fading out of the level, the filled-in columns come from frozen_fill instead of the map */
static void shift_line(NES *n, uint32_t *row, int line, int margin, int pf, int dx, int dy, int d, int leaving) {
    int w = 256 + 2 * margin;
    uint32_t hud[256];
    uint8_t is_hud[256];
    for (int x = 0; x < 256; x++) {                    /* the HUD out, the background (map) in its place */
        is_hud[x] = n->line_sprite[x] && hud_sprite(ppu_line_oam[x]);
        if (!is_hud[x]) continue;
        hud[x] = row[margin + x];
        int e = pf ? map_pal(n, x + dx, line + dy) : -1;
        /* no map (fading out of the level): the pixel beside it, as the HUD sits on open sky */
        row[margin + x] = e >= 0 ? pal_rgb(n, e) : row[margin + x - 1];
    }
    if (d > 0) {
        memmove(row, row + d, (size_t)(w - d) * sizeof *row);
        for (int i = 0; i < d; i++) {                  /* the map further right */
            int r = leaving ? (frozen_fill[line][i] == NO_ENTRY ? -1 : frozen_fill[line][i])
                  : pf && !n->ws_lock_right ? map_pal(n, 256 + margin + i + dx, line + dy) : -1;
            if (!leaving) frozen_fill[line][i] = r < 0 ? NO_ENTRY : (uint8_t)r;
            row[w - d + i] = r < 0 ? 0 : pal_rgb(n, r);
        }
    } else {
        int e = -d;
        memmove(row + e, row, (size_t)(w - e) * sizeof *row);
        for (int i = 0; i < e; i++) {                  /* the map further left */
            int l = leaving ? (frozen_fill[line][i] == NO_ENTRY ? -1 : frozen_fill[line][i])
                  : pf && !n->ws_lock_left ? map_pal(n, i - e - margin + dx, line + dy) : -1;
            if (!leaving) frozen_fill[line][i] = l < 0 ? NO_ENTRY : (uint8_t)l;
            row[i] = l < 0 ? 0 : pal_rgb(n, l);
        }
    }
    for (int x = 0; x < 256; x++) if (is_hud[x]) row[margin + x] = hud[x];   /* the HUD back, unmoved */
}

static void draw_margins(NES *n, uint32_t *row, int line, int margin, int pf, int dx, int dy, int live) {
    /* Where the game locks the camera (as in its camera code at bank D $A790) the player stops at the screen
     * edge: that margin shows nothing the player can reach, so it stays black instead of looking like an
     * invisible wall with scenery behind it. Behind the start of the current section the map is black too,
     * sliding in with the scenery (see ws_update_locks). */
    int lock_left = n->ws_lock_left, lock_right = n->ws_lock_right;
    int cam = ram_cam_x(R);
    for (int x = 0; x < margin; x++) {
        int behind = cam + x - margin + dx < n->ws_black_edge;
        int l = pf && !lock_left && !behind ? map_pal(n, x - margin + dx, line + dy) : -1;
        int r = pf && !lock_right ? map_pal(n, 256 + x + dx, line + dy) : -1;
        row[x] = l < 0 ? 0 : pal_rgb(n, l);
        row[margin + 256 + x] = r < 0 ? 0 : pal_rgb(n, r);
        if (live && margin <= 128) { frozen[line][x] = (uint8_t)l; frozen[line][margin + x] = (uint8_t)r; }
    }
}

/* Edge repair. The NES shows a few pixels the game has not finished drawing yet: with a fine scroll the last
 * 1-7 columns come from the tile column being streamed in, the left 8 pixels may be blanked, and wherever the
 * camera moves vertically the rows at the top/bottom are being rewritten (tiles and palette attributes).
 * Normally they sit at the edge of the TV picture; next to a correct margin they show up as a seam, so
 * background pixels there (never sprite pixels) are taken from the map like the margins. */
static void repair_edges(NES *n, uint32_t *row, int line, int margin, int dx, int dy) {
    int fx = n->line_scroll_x[line] & 7;
    /* any area where the camera has moved vertically (many stages do without the vertical-area flag) */
    int vertical = R[RAM_AREA_TYPE] == 1 || n->ws_vscroll;
    /* boss arenas: the boss is drawn into the nametable, not the map, and can sit in the top rows (island 7's
     * scorpion on its top platform), so the map would paint over it */
    int boss = R[RAM_AREA] >= FIRST_BOSS_AREA && R[RAM_AREA] <= LAST_BOSS_AREA;
    int edge_rows = vertical && !boss && (line < 40 || line >= 216);
    for (int x = 0; x < 256; x++) {
        /* the leftmost tile column: scrolling left, the PPU shows the column the game is about to rewrite (a stale
         * 1-8 pixel strip, hidden by the TV's overscan on a console but right next to the left margin here), and
         * the game may also blank it; either way it is taken from the map like the margin beside it */
        int fix = edge_rows || (fx && x >= 256 - fx) || x < 8;
        if (!fix || n->line_sprite[x]) continue;
        int e = map_pal(n, x + dx, line + dy);
        if (e < 0) continue;
        row[margin + x] = pal_rgb(n, e);
        frozen_mid[line][x] = (uint8_t)e;
    }
}

/* 4:3 with the "no scroll glitches" fix: the same edge repair as repair_edges on the plain NES picture: the
 * top/bottom rows while the camera moves vertically, the stale or blanked left 8 pixels and the fine-scroll
 * strip on the right where the next tile column is being streamed in. */
static int fix_vscroll = 1;
static void track_level(NES *n, const uint8_t *s);
void ws_set_fix_vscroll(int on) { fix_vscroll = on; }
int ws_fix_vscroll_on(void) { return fix_vscroll; }

void ws_snapshot_plain(NES *n) {                  /* OAM DMA without widescreen: what ws_fix_line needs */
    memcpy(n->ws_snap, n->ram, sizeof n->ws_snap);
    track_level(n, n->ws_snap);
}

void ws_fix_line(NES *n, int line) {
    R = n->ws_snap;
    int dx = 0;
    if (!in_stage(n) || !playfield_line_dx(n, line, &dx)) return;
    int edge_rows = (R[RAM_AREA_TYPE] == 1 || n->ws_vscroll) && (line < 40 || line >= 216);
    int fx = n->line_scroll_x[line] & 7;
    int dy = line_dy(n, line);
    uint32_t *row = n->framebuffer + line * 256;
    for (int x = 0; x < 256; x++) {
        if (!(edge_rows || x < 8 || (fx && x >= 256 - fx)) || n->line_sprite[x]) continue;
        int e = map_pal(n, x + dx, line + dy);
        if (e >= 0) row[x] = pal_rgb(n, e);
    }
}

/* Self-check: the same lookup must reproduce the middle the PPU drew. */
static void selfcheck_line(NES *n, int line, int dx, int dy) {
    for (int x = 0; x < 256; x++) {
        int c = map_pixel(n, x + dx, line + dy);
        if (c < 0) continue;
        ws_check_total++;
        if (nes_palette_rgb[c] == n->framebuffer[line * 256 + x]) ws_check_same++;
        else ws_col_bad[x]++;
        ws_col_n[x]++;
    }
}

static int map_screen(NES *n);
static void draw_map_margins(NES *n, uint32_t *row, int line, int margin);

/* Called by the frame loop right after the PPU drew 'line' (n->v is still that line's address):
 * the margins use the scroll the PPU used for this line, so they cannot tear against the middle. */
void ws_render_line(NES *n, int line) {
    int margin = n->ws_margin, w = 256 + 2 * margin;
    uint32_t *row = n->ws_fb + line * w;
    memcpy(row + margin, &n->framebuffer[line * 256], 256 * 4);
    /* The camera and map pointers come from the RAM snapshot taken at the last OAM DMA, i.e. at the start of
     * the NMI that set this frame's scroll from that very camera. Live RAM is already moving on while the PPU
     * draws the frame. */
    R = n->ws_snap;
    int dx = 0, dy = 0;
    int pf = in_stage(n) && playfield_line_dx(n, line, &dx);
    if (pf) dy = line_dy(n, line);
    if (leaving_level(n)) {                           /* fading out: the margins and the shift as last drawn */
        draw_frozen_line(n, row, line, margin);
        if (frozen_d[line]) shift_line(n, row, line, margin, 0, 0, 0, frozen_d[line], 1);
        return;
    }
    if (map_screen(n)) { draw_map_margins(n, row, line, margin); return; }
    int live = in_stage(n);
    draw_margins(n, row, line, margin, pf, dx, dy, live);
    if (live) memset(frozen_mid[line], NO_ENTRY, 256);
    if (pf) repair_edges(n, row, line, margin, dx, dy);
    if (pf && ws_check) selfcheck_line(n, line, dx, dy);
    int d = live ? line_shift(n, ram_cam_x(R), pf ? dx : 0, margin) : 0;
    if (pf || line == 0) view_d = d;                  /* the objects follow the playfield lines */
    if (live) frozen_d[line] = (int16_t)d;
    if (d) shift_line(n, row, line, margin, pf, dx, dy, d, 0);
}

/* ---- the world map ($70) and the island maps ($71-$78) ---------------------------------------------- */

/* A map is a single fixed screen: the margins continue its sea and sky. Each tile row repeats the strip at its
 * own edge, as long as the strip holds only "open" tiles, the ones found in the screen's first or last column
 * (sea, waves, sky), so no piece of an island gets copied. Tiles, palettes and pattern tables are read live
 * from the PPU, so the waves animate and the fades work as in the middle. Fading out into a stage the game
 * already switched the area, so the map is remembered until the fade ends. */
#define FIRST_ISLAND_MAP 0x70
#define LAST_ISLAND_MAP  0x78
#define STATE_MAP        0x01      /* $70 on the maps and the item select screen */
#define MAP_OPEN_MIN     10        /* how often an edge tile must appear on the screen to count as sea */
static int on_map;

static int map_screen(NES *n) {
    int area = R[RAM_AREA];
    /* leaving a map the game sets the next area a frame before its fade (0 from the world map, the stage from an
     * island's map): the map stays until the mode changes or another screen of its own ($64 = item select) comes */
    if (area >= FIRST_ISLAND_MAP && area <= LAST_ISLAND_MAP) on_map = 1;
    else if ((R[RAM_STATE] != STATE_MAP && R[RAM_STATE] != STATE_FADE) || area >= FIRST_MAP_AREA) on_map = 0;
    return on_map && (n->ppumask & 0x08);
}

static uint8_t nt_tile(NES *n, uint16_t nt, int col, int row) { return ppu_peek(n, (uint16_t)(nt + row * 32 + col)); }
static int nt_palette(NES *n, uint16_t nt, int col, int row) {
    uint8_t a = ppu_peek(n, (uint16_t)(nt + 0x3C0 + (row >> 2) * 8 + (col >> 2)));
    return a >> (((row & 2) << 1) | (col & 2)) & 3;
}

static void draw_map_margins(NES *n, uint32_t *row, int line, int margin) {
    int y = nt_y(n) % 240, tr = y >> 3, fy = y & 7;
    uint16_t nt = (uint16_t)(0x2000 | (n->v & 0x0800) | (n->line_scroll_x[line] & 0x100 ? 0x400 : 0));
    uint16_t bg = (n->ppuctrl & 0x10) ? 0x1000 : 0;
    /* The open tiles: in the first or last column and common on the screen (the sea and its waves cover most of
     * it; a cloud or a coast that reaches the edge is only a few tiles). plain = the commonest one. */
    static uint8_t open[256], plain;
    static uint64_t open_frame = ~0ull;
    if (open_frame != n->frame) {
        int count[256] = {0}, edge[256] = {0};
        open_frame = n->frame;
        for (int r = 0; r < 30; r++) {
            for (int c = 0; c < 32; c++) count[nt_tile(n, nt, c, r)]++;
            edge[nt_tile(n, nt, 0, r)] = edge[nt_tile(n, nt, 31, r)] = 1;
        }
        for (int t = 0; t < 256; t++) {
            open[t] = edge[t] && count[t] >= MAP_OPEN_MIN;
            if (count[t] > count[plain]) plain = (uint8_t)t;
        }
    }
    int fill0 = !(n->ppumask & 0x02);                    /* the game blanks the left 8 pixels: fill them too */
    int cols = (margin + 7) / 8;
    for (int side = 0; side < 2; side++) {
        /* the strip of open tiles at this end of the row; an even length keeps the attribute quadrants aligned */
        int strip = 0;
        while (strip < 16 && open[nt_tile(n, nt, side ? 31 - strip : strip, tr)]) strip++;
        if (strip > 1) strip &= ~1;
        int pal_col = side ? 31 : 0;                     /* no strip: plain sea in the palette of the row's sea */
        for (int c = 0; !strip && c < 32; c++)
            if (open[nt_tile(n, nt, side ? 31 - c : c, tr)]) { pal_col = side ? 31 - c : c; break; }
        for (int k = 0; k < cols + (side ? 0 : fill0); k++) {
            int out = side ? k : k - fill0;              /* tiles out from the edge; -1 = column 0 itself */
            int col = out < 0 ? 0 : !strip ? pal_col : side ? 32 - strip + out % strip : strip - 1 - out % strip;
            uint8_t t = out >= 0 && !strip ? plain : nt_tile(n, nt, col, tr);
            int p = nt_palette(n, nt, col, tr);
            uint8_t lo = ppu_peek(n, (uint16_t)(bg + t * 16 + fy)), hi = ppu_peek(n, (uint16_t)(bg + t * 16 + fy + 8));
            int x0 = side ? margin + 256 + k * 8 : margin - 8 * (out + 1);
            for (int b = 0; b < 8; b++) {
                int x = x0 + b, c = (lo >> (7 - b) & 1) | (hi >> (7 - b) & 1) << 1;
                if (x < 0 || x >= margin * 2 + 256) continue;
                if (x >= margin && x < margin + 256 && n->line_sprite[x - margin]) continue;
                row[x] = pal_rgb(n, c ? p * 4 + c : 0);
            }
        }
    }
}

/* The whole picture at once from live RAM (the method used before per-line rendering; kept for tests). */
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

/* Per mille of sampled playfield pixels (since the last call) where the margin renderer's map lookup
 * reproduces the PPU picture; -1 if nothing was sampled. Needs ws_check = 1. */
int ws_selftest(NES *n) {
    (void)n;
    int r = ws_check_total ? (int)(ws_check_same * 1000 / ws_check_total) : -1;   /* 64-bit counters */
    ws_check_same = ws_check_total = 0;
    return r;
}

/* ---- objects in the margins --------------------------------------------------------------------------
 * The game's sprite builder ($E68B) skips objects whose screen X is outside 0..255. Here they are drawn into
 * the margins with the same metasprite data (bank 6): frame -> table $8006 (< $80), $8008 ($80-$BF) or the
 * area's frame set (frames >= $C0); each piece: Y (bit 0 = reuse the previous attribute, Y = signed byte / 2),
 * tile (8x16), [attribute], X. */
int ws_spawn_extra;            /* extra spawn distance in pixels (0 = original game) */

static uint8_t b6(NES *n, uint16_t a) { return n->prg[(size_t)6 * 8192 + (a & 0x1FFF)]; }
static uint16_t b6w(NES *n, uint16_t a) { return (uint16_t)(b6(n, a) | (b6(n, (uint16_t)(a + 1)) << 8)); }

/* metasprite of an object's frame, 0 if none */
static uint16_t frame_data(NES *n, const struct WsObj *o) {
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
    return p < 0x8000 || p >= 0xA000 ? 0 : p;
}

/* one 8x8 half of a sprite piece, into the margins */
static void draw_tile8(NES *n, uint32_t *out, int w, int margin, int sx, int sy, int pattern, uint8_t attr,
                       uint32_t backdrop) {
    int clip_left = !(n->ppumask & 0x04);                /* PPU hides sprites in the left 8 pixels */
    for (int r = 0; r < 8; r++) {
        int py = sy + r;
        if (py < 0 || py >= 240) continue;
        int fr = (attr & 0x80) ? 7 - r : r;
        uint8_t lo = ppu_peek(n, (uint16_t)(pattern + fr)), hi = ppu_peek(n, (uint16_t)(pattern + fr + 8));
        for (int c = 0; c < 8; c++) {
            int px = sx + c;
            /* inside the normal screen the PPU drew the piece, except a piece starting left of x = 0 (an 8-pixel
             * sprite cannot be placed there, so the game drops it whole) and the left 8 pixels when the PPU
             * blanks them */
            if (px >= 0 && px < 256 && !(sx < 0) && !(px < 8 && clip_left)) continue;
            /* a margin the camera keeps locked (boss arenas, section ends) is a wall the player can't pass: it stays
             * black, so objects leaving through it vanish at the edge as on the console */
            if ((px < 0 && n->ws_lock_left) || (px >= 256 && n->ws_lock_right)) continue;
            int ix = px + margin - view_d;                 /* view shift at a section wall */
            if (ix < 0 || ix >= w) continue;
            int bit = (attr & 0x40) ? c : 7 - c;
            int v = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
            if (!v) continue;
            if ((attr & 0x20) && out[py * w + ix] != backdrop) continue;   /* behind the background */
            int entry = 0x10 + (attr & 3) * 4 + v;
            out[py * w + ix] = pal_rgb(n, entry);
            if (margin <= 128 && !view_d && (px < 0 || px >= 256)) frozen[py][px < 0 ? ix : ix - 256] = (uint8_t)entry;
        }
    }
}

static void draw_object(NES *n, const struct WsObj *o, uint32_t *out, int w, int margin) {
    uint32_t backdrop = pal_rgb(n, 0);
    uint16_t p = frame_data(n, o);
    if (!p) return;
    int count = b6(n, p++);
    if (count == 0 || count > 40) return;
    uint8_t attr = 0;
    for (int k = 0; k < count; k++) {
        uint8_t yb = b6(n, p++), tile = b6(n, p++);
        if (!(yb & 1)) attr = (uint8_t)(b6(n, p++) | ((o->flags & 4) << 3));   /* mirrored object: flip X */
        int xo = (int8_t)b6(n, p++), yo = ((int8_t)yb) >> 1;
        int sx = o->x + xo, sy = o->y + yo + 1;
        uint16_t table = (tile & 1) ? 0x1000 : 0;       /* 8x16 sprites: bit 0 picks the pattern table */
        for (int half = 0; half < 2; half++) {
            int t = (tile & 0xFE) | ((attr & 0x80) ? 1 - half : half);         /* vertical flip swaps halves */
            draw_tile8(n, out, w, margin, sx, sy + half * 8, table + t * 16, attr, backdrop);
        }
    }
}

/* Sprites in the margins: the objects as the game drew them into the sprites the PPU shows this frame
 * (ws_DrawHook), so objects crossing the screen edge stay in one piece. */
void ws_render_objects(NES *n, uint32_t *out, int margin) {
    if (!in_stage(n)) return;
    int w = 256 + 2 * margin;
    for (int slot = 15; slot >= 0; slot--) {   /* slot 0, the player: only the pieces the PPU hid (left 8 px) */
        const struct WsObj *o = &n->ws_obj_shown[slot];
        if (!o->drawn) continue;
        if ((o->flags & 0x03) != 0x03) continue;               /* active and visible, like the game ($E68B) */
        if ((uint16_t)o->x >> 8 == 0xFE) continue;             /* the game skips these too */
        /* Frames below $80 come from the player's frame table ($8006). Another object only takes one for a moment
         * while still off-screen: the fox of area $30 is player frame $02 for 3 frames as it starts running in from
         * the left, so the margin showed a second Higgins. The console never displays it; neither do the margins. */
        if (slot > 1 && o->frame < 0x80) continue;
        if (o->x < -margin - 128 || o->x > 256 + margin + 128) continue;
        draw_object(n, o, out, w, margin);
    }
}

/* ---- switching widescreen on and off ---------------------------------------------------------------- */

void ws_enable(NES *n, uint32_t *buf, int margin) {
    static int saved_limit;
    int on = margin > 0, was_on = n->ws_margin > 0;
    if (margin > WS_MARGIN_MAX) margin = WS_MARGIN_MAX;
    ws_spawn_extra = on ? margin : 0;                    /* objects spawn as far out as the margin reaches */
    spawn_enabled = on;
    nes_overclock_lines = on ? WS_OVERCLOCK_LINES : 0;   /* more objects alive: extra CPU time, no slowdown */
    n->ws_margin = on ? margin : 0;
    n->ws_fb = on ? buf : NULL;
    /* no 8-sprites-per-line flicker in widescreen: it would cut objects at the margin seams; a change of width
     * (auto, while the window is resized) keeps what was saved when it was turned on */
    if (on && !was_on) { saved_limit = n->opt_no_sprite_limit; n->opt_no_sprite_limit = 1; }
    else if (!on && was_on) n->opt_no_sprite_limit = (uint8_t)saved_limit;
}

/* ---- state updated at each OAM DMA snapshot --------------------------------------------------------- */

/* Which level is loaded (margins stay on during its fades) and whether its camera ever moved vertically. */
static void track_level(NES *n, const uint8_t *s) {
    uint16_t cam_y = ram_cam_y(s);
    if (s[RAM_STATE] == STATE_PLAY && s[RAM_AREA] < FIRST_MAP_AREA) {
        if (!n->ws_level_ok || n->ws_level_area != s[RAM_AREA]) {
            n->ws_level_area = s[RAM_AREA]; n->ws_vscroll = 0; n->ws_first_cam_y = cam_y;
        }
        n->ws_level_ok = 1;
        if (cam_y != n->ws_first_cam_y) n->ws_vscroll = 1;
    } else if (s[RAM_STATE] != STATE_FADE) {        /* map, title, menus: no level */
        n->ws_level_ok = 0;
        /* and no section wall: back in the same stage after a death (same area) the old wall would shift the view
         * through the fade in, until the first play frame drops it (an 8 px jump) */
        ws_sec_armed = -1;
    }
}

/* The game clears the lock bits and sets them again every frame (bank B $AAB4); on a lag frame the snapshot can
 * fall between the two writes and see "unlocked" for one frame, which made the black margin flash. So a lock
 * stays on until the camera actually moves. */
static void update_scroll_locks(NES *n, const uint8_t *s, uint16_t cam) {
    int moved = cam != n->ws_lock_cam;
    /* bit 1 is the section lock set by $AAB4, which update_section_edge handles (black only once the scenery
     * left the view); bit 3 is a permanent lock (rooms set $C0 = $CA/$CF) */
    int sections = n->ws_sec_valid && n->ws_sec_area == s[RAM_AREA];
    n->ws_lock_left = (s[RAM_CAM_LOCK] & (sections ? 0x08 : 0x0A)) || (n->ws_lock_left && !moved);
    n->ws_lock_right = (s[RAM_CAM_LOCK] & 0x05) || (n->ws_lock_right && !moved);
    /* kept through the fade out of a level, or a locked margin fills with the map (boss arena floor) */
    if (s[RAM_STATE] != STATE_PLAY && s[RAM_STATE] != STATE_FADE) n->ws_lock_left = n->ws_lock_right = 0;
    n->ws_lock_cam = cam;
}

/* Section walls: the camera can't scroll back past the start of the current section, moved back by the margin in
 * widescreen (ws_SectionLock) so the scenery the margin showed is reachable. Scenery behind it turns
 * black only once it has scrolled out of the left margin (so nothing disappears while it is still on view):
 * the black edge follows the margin's left edge up to the section start, and stays there. */
static void update_section_edge(NES *n, const uint8_t *s, uint16_t cam) {
    int32_t sec_x = -1000000, sec = -1, wall = -1000000;
    if (n->ws_sec_valid && n->ws_sec_area == s[RAM_AREA] && ws_sec_armed > 0) {
        sec = ws_sec_armed; sec_x = wall = sec * 256 + 8 - n->ws_margin;
        if (cam < sec_x) sec_x = cam;
    }
    int32_t view_left = cam - n->ws_margin;
    if (sec != n->ws_black_sec) { n->ws_black_sec = sec; n->ws_black_edge = view_left < sec_x ? view_left : sec_x; }
    else if (view_left > n->ws_black_edge) n->ws_black_edge = view_left;
    if (n->ws_black_edge > sec_x) n->ws_black_edge = sec_x;
    /* The view edge follows the black edge but stops at the nominal wall, without the black edge's pull back to
     * the camera: the camera halts anywhere in the 8 px before the wall, and following that step (or the step
     * back when it leaves) would nudge the whole picture. */
    static int view_sec = -2;
    if (sec != view_sec) { view_sec = sec; view_edge = view_left < wall ? view_left : wall; }
    else if (view_left > view_edge) view_edge = view_left < wall ? view_left : wall;
    if (sec < 0) view_edge = -1000000;
}

void ws_update_locks(NES *n) {
    const uint8_t *s = n->ws_snap;
    uint16_t cam = ram_cam_x(s);
    track_level(n, s);
    update_scroll_locks(n, s, cam);
    update_section_edge(n, s, cam);
    ws_meter_dma(n);
    /* view shift: as much as the black behind the section wall would show */
    view_on = ws_sec_armed > 0 && n->ws_sec_valid && n->ws_sec_area == s[RAM_AREA]
           && (s[RAM_STATE] == STATE_PLAY || s[RAM_STATE] == STATE_FADE);
    const uint8_t *keep = R; R = s;
    int d = s[RAM_AREA] < FIRST_MAP_AREA ? line_shift(n, cam, 0, n->ws_margin) : 0;
    R = keep;
    if (d < 0) d = 0;
    if (d > n->ws_margin) d = n->ws_margin;
    /* enemies still spawn outside the wider right side; in boss arenas the game's own distance (and with it the
     * game's own code at every widescreen patch, which checks ws_spawn_extra) */
    if (ws_spawn_extra) spawn_enabled = 1;
    if (spawn_enabled) ws_spawn_extra = boss_arena(s) ? 0 : n->ws_margin + d;
}

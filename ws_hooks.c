/* Widescreen hooks (port code). recomp.py inserts calls to these at the game addresses listed in
 * ws_patches.txt; together with the immediate-operand overrides listed there they make the game spawn,
 * keep and reveal objects across the wider view. Nothing here contains or reimplements game code: the hooks
 * observe RAM, adjust a few numbers, or call the game's own routines.
 *
 *   hook   : observes only (both modes)
 *   wshook : widescreen only, may change state, then the game's code at that address runs
 *   wsjump : widescreen only, returns 0 (run the game's code as is) or the game address to continue at */
#include "nes.h"
#include "game_ram.h"

#ifdef RECOMP
void call6502(NES *n, uint16_t target, uint16_t jsr_site);   /* through the recompiled code (oracle.c) */
#define CALL_GAME call6502
#else
#define CALL_GAME cpu_call_interp                               /* interpreter build */
#endif

int ws_spawn_cur;   /* extra spawn distance used by the overridden spawn-column immediates (bank E $D9A6-$D9C4) */

/* $E68B DrawObjectMetasprite, X = object slot: remember the object exactly as the game turns it into sprites
 * (the game moves objects for the scroll after drawing them, so RAM at the OAM DMA is a pixel or two off) */
/* the energy meter (object slot 1) is part of the HUD: the OAM entries it got, as 17 + the sprite count $0D */
int ws_meter_from = -1, ws_meter_to = -1;              /* of the sprites on screen */
static int meter_from = -1, meter_to = -1, meter_open;  /* being built */
void ws_meter_dma(NES *n) {                             /* at the OAM DMA: the built sprites go on screen */
    if (meter_open) { meter_to = 17 + n->ram[0x0D]; meter_open = 0; }
    ws_meter_from = meter_from; ws_meter_to = meter_to;
    meter_from = meter_to = -1;
}

void ws_DrawHook(NES *n) {
    if (!n->ws_margin || n->is_shadow) return;
    int s = n->x & 15;
    if (meter_open) { meter_to = 17 + n->ram[0x0D]; meter_open = 0; }
    if (s == 1) { meter_from = 17 + n->ram[0x0D]; meter_open = 1; }
    struct WsObj *o = &n->ws_obj_build[s];
    o->x = (int16_t)obj_x(n->ram, s);
    o->y = n->ram[OBJ_Y_LO + s];
    o->frame = n->ram[OBJ_FRAME + s];
    o->flags = n->ram[OBJ_FLAGS + s];
    o->frameset = n->ram[RAM_FRAMESET];
    o->drawn = 1;
}

/* bank B $AAB4: the camera can't scroll back past a section start (screen hi & $00 == $01, lo < 8: lock bit 1
 * of $C0). Widescreen applies the test to cam + margin, so the camera can go back as far as the left margin
 * showed and that scenery is reachable instead of an invisible wall. The rule is also remembered so widescreen
 * can black out what lies behind the moved wall (update_section_edge). (The player can't simply walk into the
 * margin: the game keeps its screen X in 0-255 and a high byte $0590 != 0 means off screen.) */
int ws_sec_armed = -1;          /* section start (screen) the camera has reached in this area: the wall */
uint16_t ws_SectionLock(NES *n) {
    if (!n->ws_margin) return 0;
    uint8_t mask = n->ram[0x00], val = n->ram[0x01];   /* the rule is in the routine's scratch bytes $00/$01 */
    uint16_t cam = ram_cam_x(n->ram);
    static uint16_t last_cam;
    int jumped = cam > last_cam ? cam - last_cam > 64 : last_cam - cam > 64;   /* a loaded state, a door */
    int fresh = !n->ws_sec_valid || n->ws_sec_area != n->ram[RAM_AREA] || jumped;
    /* not known yet (the wall isn't in a save state): the camera may be up to the margin behind the wall it had
     * passed, as it can be in play, so that wall counts */
    int k = (cam + (fresh || ws_sec_armed < 0 ? n->ws_margin : 0)) >> 8;
    while (k > 0 && (k & mask) != val) k--;            /* the section the camera is in */
    if (!n->is_shadow) {
        last_cam = cam;
        if (fresh) ws_sec_armed = -1;
        n->ws_sec_mask = mask; n->ws_sec_val = val;
        n->ws_sec_area = n->ram[RAM_AREA];
        n->ws_sec_valid = 1;
        /* the wall is armed once the camera got past the section start, as in the game; what was on view then
         * stays reachable, and what lies further back was never on view (it slides in black) */
        if ((k & mask) == val && k > ws_sec_armed) ws_sec_armed = k;
    }
    n->ram[RAM_CAM_LOCK] &= 0xFC;
    if (ws_sec_armed > 0 && (int32_t)cam < ws_sec_armed * 256 - n->ws_margin + 8) n->ram[RAM_CAM_LOCK] |= 0x02;
    return 0xAACE;                                      /* its RTS */
}

/* bank E $D975 ObjectSpawner entry. The spawn column is ws_spawn_extra further out (immediate overrides).
 * On the first scroll in a direction after entering a room (or a camera jump), the columns between the
 * original spawn column and the widescreen one are already in view and would never be crossed, so the
 * spawner is run once for each of them first (e.g. the free hammer in boss rooms, first springboards). */
void ws_SpawnSweep(NES *n) {
    static int busy;
    static uint8_t last_area = 0xFF, swept;                /* swept: bit 0 right, bit 1 left */
    static uint16_t last_cam;
    if (busy) return;
    uint16_t cam = ram_cam_x(n->ram);
    uint8_t area = n->ram[RAM_AREA];
    int jump = cam > last_cam ? cam - last_cam > 64 : last_cam - cam > 64;
    if (area != last_area || jump) swept = 0;
    last_area = area; last_cam = cam;
    uint8_t dir = n->ram[RAM_SCROLL_DIR] & 0x03;                /* 1 = right, 2 = left */
    int vertical = n->ram[RAM_SUBSTATE] >= 5 && n->ram[RAM_AREA_TYPE] == 1;   /* the game uses another spawner */
    if (area < FIRST_MAP_AREA && !vertical && (dir == 1 || dir == 2) && !(swept & dir)) {
        swept |= dir;
        busy = 1;
        for (int d = 0; d < ws_spawn_extra; d += 32) {
            ws_spawn_cur = d;
            CALL_GAME(n, 0xD975, 0xD972);                    /* returns to $D975, where the real call goes on */
        }
        busy = 0;
    }
    ws_spawn_cur = ws_spawn_extra;
}

/* bank C $B69F script op $57 "wait until on screen": fruit hides until x < arg so that it never pops up inside
 * the TV picture. In widescreen the visible area ends at 256 + margin: keep waiting ($B6B4) while the object is
 * beyond that, go on ($B6BE) once it entered the margin. Objects below the screen keep the game's own test. */
uint16_t ws_RevealCheck(NES *n) {
    uint8_t s = n->ram[RAM_CUR_OBJ];
    if (n->ram[OBJ_Y_HI + s] & 0x80) return 0;
    return obj_x(n->ram, s) >= 256 + ws_spawn_extra ? 0xB6B4 : 0xB6BE;
}

/* ---- gameplay options (launcher Gameplay tab) ------------------------------------------------------------
 * Not widescreen: each is its own choice, off by default, and when off every function below leaves the game's
 * own code to run. Applied by address (optjump/optimm in ws_patches.txt), in the interpreter and the
 * recompiled code alike. */
int opt_inf_energy, opt_inf_lives, opt_big_inventory, opt_start_items;

/* bank E $D034 DEC $07D3: energy drops by one bar every 180 frames. Infinite energy skips it (damage still
 * costs energy) and continues at $D037. */
uint16_t opt_EnergyDrain(NES *n) { (void)n; return opt_inf_energy ? 0xD037 : 0; }

/* Start with max lives (opt_inf_lives): the two LDA #$03 before STA $07D2, new game (bank F $E0A7) and game
 * over (bank A $BD69), load 9 instead, or 99 with large inventory (optimm in ws_patches.txt). Lives are then lost
 * and won as usual. */

/* bank A $B8D3: the item list queues the count as a 1-tile PPU string (length 1, tile $30 + count, then the
 * $00 terminator) in the buffer at $0480,X; the address (row of the item, column 11) is already queued. The
 * row reads: column 9 "x" ($58), 10 blank, 11 the digit, 12 blank, 13 the box border.
 * When counts can go past 9 (large inventory) the whole field, columns 8-12, is rewritten with the "x" kept in
 * its column on every row and the number right-aligned, ones always in column 11 (clear of the border):
 *   under 10:  blank  x  blank  ones  blank     (exactly the original look)
 *   10 and up: blank  x  tens   ones  blank
 * Rewriting all five columns every time means no stale digit is left behind when a count drops (10 -> 9
 * used to leave "90"). The registers end as after the original code, which continues at $B8EA (STX $6C). */
uint16_t opt_TwoDigitCount(NES *n) {
    if (!opt_big_inventory) return 0;
    uint8_t item = n->ram[0x8A], count = n->ram[0x07C8 + item];
    uint8_t x = n->x;
    n->ram[0x0480 + (uint8_t)(x - 1)] -= 3;              /* address low byte: column 11 -> 8 */
    const uint8_t two[5] = { 0x00, 0x58, (uint8_t)(0x30 + count / 10 % 10), (uint8_t)(0x30 + count % 10), 0x00 };
    const uint8_t one[5] = { 0x00, 0x58, 0x00, (uint8_t)(0x30 + count % 10), 0x00 };
    const uint8_t *t = count >= 10 ? two : one;
    n->ram[0x0480 + x++] = 5;
    for (int i = 0; i < 5; i++) n->ram[0x0480 + x++] = t[i];
    n->ram[0x0480 + x] = 0;
    n->x = x; n->y = item; n->a = 0;
    n->p = (uint8_t)((n->p & ~0x83) | 0x02);         /* LDA #$00: Z set, N clear; ADC left carry clear */
    return 0xB8EA;
}

/* Lives counter ($07D2) in the HUD: the stage ($CF31) and the island map ($B7F1) build it from two sprite
 * slots, 6 the life icon (tile $11, 12 px left of the digit) and 7 the digit (tile $21 + 2 * lives); slots are
 * attr $0720, x $0730, y $0740, tile $0750 (attr 0 = hidden). With large inventory lives can reach 99: from 10
 * on, slot 7 shows the tens and slot 8 the ones, 8 px to its right; the icon stays where the game put it, so the
 * count never leaves the item-select picture frame (there is room on the right, none on the left). The game only
 * uses slots 0-7 (CopySpritesToOam copies all 16), so slot 8 is ours; opt_frame hides it when the HUD goes away
 * or the count drops under 10. Runs after the game wrote both slots, not on every frame. */
#define LIFE_ONES 8
uint16_t opt_LivesHud(NES *n) {
    uint8_t *r = n->ram, lives = r[0x07D2];
    if (!opt_big_inventory || lives < 10) { r[0x0720 + LIFE_ONES] = 0; return 0; }
    r[0x0720 + LIFE_ONES] = r[0x0727];                   /* ones: like the game's digit, 8 px to the right */
    r[0x0730 + LIFE_ONES] = (uint8_t)(r[0x0737] + 8);
    r[0x0740 + LIFE_ONES] = r[0x0747];
    r[0x0750 + LIFE_ONES] = (uint8_t)(0x21 + 2 * (lives % 10));
    r[0x0757] = (uint8_t)(0x21 + 2 * (lives / 10 % 10));
    return 0;
}

/* before every frame: the ones digit goes when the lives HUD does (slot 7 hidden) or under 10 lives */
void opt_frame(NES *n) {
    uint8_t *r = n->ram;
    if (r[0x0720 + LIFE_ONES] && (!r[0x0727] || !opt_big_inventory || r[0x07D2] < 10)) r[0x0720 + LIFE_ONES] = 0;
}

/* Start with 9 of each item (the game's own maximum): the five counters $07C8-$07CC are cleared on a new game (bank A $A825-$A833)
 * and by the game-over routine $AB04. */
static void fill_items(NES *n) { for (int i = 0; i < 5; i++) n->ram[0x07C8 + i] = 9; }
uint16_t opt_NewGameItems(NES *n) {             /* $A836, right after the clearing stores: refill, carry on */
    if (opt_start_items) fill_items(n);
    return 0;
}
uint16_t opt_ResetItems(NES *n) {               /* $AB04 LDA #$00 / STA x5 / RTS: fill instead, go to the RTS */
    if (!opt_start_items) return 0;
    fill_items(n);
    n->a = 0;
    n->p = (uint8_t)((n->p & ~0x80) | 0x02);       /* as after LDA #$00 */
    return 0xAB15;
}

/* ---- experimental: visit every stage ----------------------------------------------------------------------
 * After each stage the island map picks the next node by itself (bank A $B676 -> $E6). The boss node ($F5) is
 * just another stage to it, and clearing it ends the island, so a normal run skips stages. With this option the
 * route stays the game's own, but when it heads for the boss node while other stages are still uncleared, the
 * boss runs away: it slides, on screen, to the next uncleared node (the same choice as the game's own move after
 * a death in the arena, $BD01), and the node the player reaches is played as a normal stage. The boss fight
 * comes when its node is the last stage left. */
int opt_all_stages;

#define BOSS_RUN_FRAMES 48
static struct { int active, t; uint8_t x0, y0, x1, y1; } boss_run;

/* map position of a node on the current island: table $A53E[island-1] -> (x, y) per node; 0 if none */
static int node_pos(NES *n, int node, uint8_t *x, uint8_t *y) {
    int island = n->ram[0xD0];
    uint16_t tab = 0xA53E + 2 * (island - 1);
    uint16_t base = (uint16_t)(nes_read(n, tab) | nes_read(n, tab + 1) << 8);
    *x = nes_read(n, base + 2 * node);
    *y = nes_read(n, base + 2 * node + 1);
    return *x != 0xFF;
}

/* bank A $B461, right after the route ($B676) chose $E6 */
uint16_t opt_BossRunsAway(NES *n) {
    boss_run.active = 0;
    if (!opt_all_stages) return 0;
    uint8_t *ram = n->ram, boss = ram[0xF5];
    if (ram[0xE6] != boss) return 0;
    int next = -1;
    for (int k = 1; k < 32 && next < 0; k++) {          /* next uncleared node after the boss's, wrapping */
        int i = (boss + k) & 31;
        if (ram[0x03E0 + i] < 0x50) next = i;
    }
    if (next < 0) return 0;                             /* the boss's node is the last stage: fight */
    uint8_t x, y;
    ram[0xF5] = (uint8_t)next;
    if (!node_pos(n, next, &x, &y)) return 0;
    boss_run.x0 = ram[0x0612]; boss_run.y0 = ram[0x0622];
    boss_run.x1 = x; boss_run.y1 = y;
    boss_run.t = 0;
    boss_run.active = 1;
    return 0;
}

/* bank A $B54E (player walking) and $B56F (waiting for a button): one step of the boss's slide per frame */
uint16_t opt_BossRunFrame(NES *n) {
    if (!boss_run.active || !opt_all_stages) return 0;
    int t = ++boss_run.t;
    n->ram[0x0612] = (uint8_t)(boss_run.x0 + (boss_run.x1 - boss_run.x0) * t / BOSS_RUN_FRAMES);
    n->ram[0x0622] = (uint8_t)(boss_run.y0 + (boss_run.y1 - boss_run.y0) * t / BOSS_RUN_FRAMES);
    if (t >= BOSS_RUN_FRAMES) boss_run.active = 0;
    return 0;
}

/* bank C $B8FD, script op $5B: the player just touched a key, which would now turn into the lift that carries
 * him to a bonus room. Key $1A leads to the warp room ("skip this island"), which would end a visit-every-stage
 * run early: with that option it gives a life instead (the game's own extra-life routine $D013: +1 life,
 * capped at 9, with the 1-up jingle) and the key is removed through the script's despawn path ($A4C9). */
uint16_t opt_WarpKeyLife(NES *n) {
    if (!opt_all_stages || n->ram[0x0650 + (n->x & 15)] != 0x1A) return 0;
    CALL_GAME(n, 0xD013, 0xCFD7);
    return 0xA4C9;
}

/* bank F $F685, end of a stage: the game is about to load the egg room ($D2 = $58; boss stages come here with
 * their own area). With "skip the egg room" the chosen egg is applied here and the game goes straight to the
 * island map, as the room's exit ($F885) does. Everything about the eggs is read from the user's ROM:
 *  - the room deals 8 eggs into slots 6-13 from row ($82 & 7) of the type table at bank B $A964;
 *  - each egg's script gives op27(value) at byte 26: $FF = extra life ($D013), else score ($CF5F, A = value);
 *  - the slot picked goes to $E7, which steers the next move on the island map (bank A $B676). */
int opt_skip_eggs, opt_egg_choice = 8;                  /* choice 0-7 = egg 1-8, 8 = random */

static uint8_t prg_at(NES *n, int bank, uint16_t addr) {
    size_t o = (size_t)bank * 0x2000 + (addr & 0x1FFF);
    return o < n->prg_size ? n->prg[o] : 0;
}

uint16_t opt_SkipEggRoom(NES *n) {
    if (!opt_skip_eggs || n->ram[0xD2] != 0x58) return 0;
    uint8_t rng = n->ram[0x82];
    int slot = opt_egg_choice < 8 ? opt_egg_choice : (rng >> 3) & 7;
    uint8_t type = prg_at(n, 11, (uint16_t)(0xA964 + (rng & 7) * 8 + slot));
    uint16_t table = (uint16_t)(prg_at(n, 7, 0x8012) | prg_at(n, 7, 0x8013) << 8);
    uint16_t script = (uint16_t)(prg_at(n, 7, (uint16_t)(table + 2 * type)) | prg_at(n, 7, (uint16_t)(table + 2 * type + 1)) << 8);
    uint8_t value = prg_at(n, 7, (uint16_t)(script + 26));
    if (value == 0xFF) CALL_GAME(n, 0xD013, 0xCFD7);       /* +1 life (up to 9) with the 1-up jingle */
    else { n->a = value; CALL_GAME(n, 0xCF5F, 0xDE59); }   /* the egg's points, pending in $07D0/$07D1 */
    for (int i = 0; i < 1000 && (n->ram[0x7D0] | n->ram[0x7D1]); i++)
        CALL_GAME(n, 0xC02D, 0xF89D);                     /* into the score, as the room does before leaving */
    n->ram[0xE7] = (uint8_t)(6 + slot);
    n->ram[0xF3] = 0;
    n->a = 0x01; n->x = 0x08;                             /* island map, as the room's exit at $F885 */
    return 0xF9A1;
}

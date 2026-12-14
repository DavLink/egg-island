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
void ws_DrawHook(NES *n) {
    if (!n->ws_margin || n->is_shadow) return;
    int s = n->x & 15;
    struct WsObj *o = &n->ws_obj_build[s];
    o->x = (int16_t)obj_x(n->ram, s);
    o->y = n->ram[OBJ_Y_LO + s];
    o->frame = n->ram[OBJ_FRAME + s];
    o->flags = n->ram[OBJ_FLAGS + s];
    o->frameset = n->ram[RAM_FRAMESET];
    o->drawn = 1;
}

/* bank B $AAB4: the camera may not scroll back past the start of a section, a screen where
 * (screen & mask) == value (it locks there with $C0 bit 1). Remember the rule so widescreen can black out
 * everything behind the section start as the camera approaches it. */
void ws_SectionHook(NES *n) {
    if (!n->ws_margin || n->is_shadow) return;
    n->ws_sec_mask = n->ram[0x00];          /* the rule is in the routine's scratch bytes $00/$01 */
    n->ws_sec_val = n->ram[0x01];
    n->ws_sec_area = n->ram[RAM_AREA];
    n->ws_sec_valid = 1;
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

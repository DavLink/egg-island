/* Names for the game's RAM locations that the port reads (widescreen, hooks, debugging tools).
 * These are addresses only, found by reverse engineering; the values always come from the running game. */
#ifndef GAME_RAM_H
#define GAME_RAM_H
#include <stdint.h>

/* ---- game state ---- */
#define RAM_STATE       0x70    /* main state: 1 = map, 2 = playing a level, $0A = fade between screens */
#define RAM_SUBSTATE    0x71
#define RAM_AREA        0xD2    /* area being played: < $60 levels (and bonus rooms), >= $60 maps and menus */
#define RAM_AREA_TYPE   0x7D    /* 1 = vertical area */
#define RAM_SCROLL_DIR  0x7E    /* bits 0-1: camera scrolled this frame, 1 = right, 2 = left */
#define RAM_CUR_OBJ     0x7F    /* object slot the game is currently processing */
#define RAM_CAM_LOCK    0xC0    /* camera locks: bits $0A stop scrolling left, $05 stop scrolling right */
#define RAM_LEVEL_BANK  0xC8    /* PRG bank holding the level data */
#define RAM_FRAMESET    0x32    /* sprite frame set of the area (frames >= $C0) */
#define RAM_CAM_X       0xB2    /* camera X, 16 bits (lo, hi) */
#define RAM_CAM_Y       0xB4    /* camera Y: line in screen (lo), screen row (hi) */

#define STATE_PLAY      0x02
#define STATE_FADE      0x0A
#define FIRST_MAP_AREA  0x60
#define FIRST_BOSS_AREA 0x50    /* $50-$57: boss arenas of islands 1-8 */
#define LAST_BOSS_AREA  0x57

/* ---- object tables: 16 slots each, indexed by slot ---- */
#define OBJ_FLAGS       0x600   /* bits 0-1 active/visible, bit 2 mirrored */
#define OBJ_X_LO        0x610   /* screen X (16 bits, signed) */
#define OBJ_X_HI        0x590
#define OBJ_Y_LO        0x620   /* screen Y (16 bits; hi bit 7 = above the screen) */
#define OBJ_Y_HI        0x5A0
#define OBJ_FRAME       0x630   /* sprite frame */
#define OBJ_TYPE        0x640

static inline uint16_t ram_word(const uint8_t *r, uint16_t at) { return (uint16_t)(r[at] | (r[at + 1] << 8)); }
static inline uint16_t ram_cam_x(const uint8_t *r) { return ram_word(r, RAM_CAM_X); }
static inline uint16_t ram_cam_y(const uint8_t *r) { return ram_word(r, RAM_CAM_Y); }
static inline int obj_x(const uint8_t *r, int slot) {
    return (int16_t)(r[OBJ_X_LO + slot] | (r[OBJ_X_HI + slot] << 8));
}
#endif

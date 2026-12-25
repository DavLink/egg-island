/* Save files: three games kept next to the ROM (<rom>.save1..3), saved by themselves after every stage, separate
 * from the save state (F5/F9) and the session. Each file is a header (what the launcher shows, and the island's
 * items and lives for a kinder game over) followed by a whole state, as nes_save_state writes it.
 * Everything here reads and writes the game's RAM between frames: no game code is changed. */
#ifndef SAVEFILE_H
#define SAVEFILE_H
#include <stdint.h>
#include "nes.h"

#define SF_COUNT   3
#define SF_THUMB_W 64
#define SF_THUMB_H 60
#define SF_MAGIC   0x46474745u          /* "EGGF" */
#define SF_VERSION 1
#define SF_FLAG_EXPERIMENTAL 1          /* saved while "visit every stage" or "skip the egg room" was on */

typedef struct {
    uint32_t magic, version, flags;
    uint8_t  island, cleared, lives, nodes;       /* $D0, $F0 nodes of the island grid, $07D2, nodes on the island */
    uint8_t  island_items[5], island_lives, island_ref, pad;   /* $07C8-$07CC and lives when island_ref was reached */
    uint32_t play_seconds;
    int64_t  saved_at;                            /* time() */
    uint8_t  progress[0x100];                     /* $0700-$07FF */
    uint8_t  grid[0x20];                          /* $03E0-$03FF: the island's nodes */
    uint32_t thumb[SF_THUMB_W * SF_THUMB_H];      /* the island map, 0xAARRGGBB */
    uint32_t state_size;                          /* nes_state_file_size() when saved */
    uint32_t pad2;
} SaveHeader;

/* 0 ok, -1 no file, -2 not a save file or from a different version of the port (the state can't be loaded) */
int  sf_read_header(const char *path, SaveHeader *h);
int  sf_load(const char *path, NES *n, SaveHeader *h);   /* 0 ok */
int  sf_has_backup(const char *path);
int  sf_undo(const char *path);                          /* the previous save back in place; 0 ok */
void sf_delete(const char *path);

/* The game being played, when it belongs to a file. */
typedef struct {
    int linked;                 /* 0: nothing is saved */
    char path[1100];
    SaveHeader h;               /* what the file holds (zero for a new game) */
    int armed;                  /* a stage was cleared since the last save */
    int stable;                 /* frames spent on the item-select screen */
    int gameover;               /* a game over happened: give the island's items back when the game continues */
    uint32_t frames;            /* played since the last save */
    uint32_t thumb[SF_THUMB_W * SF_THUMB_H];
    int have_thumb;
} SaveRun;

void sf_link_new(SaveRun *r, const char *path);           /* a new game that saves into path */
int  sf_link_continue(SaveRun *r, const char *path, NES *n);   /* load path and keep saving into it; 0 ok */
int  sf_link_existing(SaveRun *r, const char *path);      /* the game already running belongs to path (session) */
void sf_unlink(SaveRun *r);
/* After every frame. Returns SF_SAVED or SF_SAVE_FAILED when it wrote the file, SF_RESTORED when it gave the island's
 * items and lives back after a game over, else 0. experimental: an experimental option is on. */
enum { SF_SAVED = 1, SF_SAVE_FAILED, SF_RESTORED };
int  sf_tick(SaveRun *r, NES *n, int experimental);

#endif

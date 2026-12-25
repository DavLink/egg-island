/* Save files: see savefile.h. Found with the headless runner (DEVELOPMENT.md, "Save files"):
 *  - clearing a stage marks its node $F0 in the island grid ($03E0-$03FF); beating a boss moves $D0 to the next island;
 *  - after every stage, and when an island starts, the game ends up on the item-select screen ($70 = 1, $71 = $13)
 *    and waits there for the player: a calm moment, and where a continued game should start;
 *  - just before it, the island map is on screen ($70 = 1, $71 = $0B/$0C, map area >= $60): the file's picture;
 *  - a game over is the death state ($70 = 3) with no lives left ($07D2 = 0). When the player continues, the title
 *    clears the items ($07C8-$07CC) and sets 3 lives; the game then goes back to the island map ($70 = 1). */
#include "savefile.h"
#include "game_ram.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define RAM_LIVES   0x7D2
#define RAM_ITEMS   0x7C8                /* 5 counters */
#define RAM_ISLAND  0xD0
#define GRID        0x3E0
#define SUB_MAP_A   0x0B                 /* island map: the player walks to the next node */
#define SUB_MAP_B   0x0C
#define SUB_ITEMS   0x13                 /* item select: waits for the player */
#define STATE_DEATH 0x03
#define STABLE_FRAMES 10

int sf_read_header(const char *path, SaveHeader *h) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int ok = fread(h, sizeof *h, 1, f) == 1;
    fclose(f);
    if (!ok || h->magic != SF_MAGIC || h->version != SF_VERSION) return -2;
    if (h->state_size != nes_state_file_size()) return -2;
    return 0;
}

int sf_load(const char *path, NES *n, SaveHeader *h) {
    if (sf_read_header(path, h)) return -1;
    return nes_load_state_at(n, path, (long)sizeof *h);
}

static void bak_path(const char *path, char *out, int size) { snprintf(out, (size_t)size, "%s.bak", path); }

int sf_has_backup(const char *path) {
    char b[1200];
    SaveHeader h;
    bak_path(path, b, sizeof b);
    return sf_read_header(b, &h) == 0;
}

int sf_undo(const char *path) {
    char b[1200];
    bak_path(path, b, sizeof b);
    if (!sf_has_backup(path)) return -1;
    remove(path);
    return rename(b, path) == 0 ? 0 : -1;
}

void sf_delete(const char *path) {
    char b[1200];
    bak_path(path, b, sizeof b);
    remove(path);
    remove(b);
}

/* the previous save becomes <path>.bak, then the new one is written (to a .tmp first, then renamed) */
static int write_file(const char *path, const SaveHeader *h, NES *n) {
    char b[1200];
    bak_path(path, b, sizeof b);
    FILE *t = fopen(path, "rb");
    int had = t != NULL;
    if (t) fclose(t);
    if (had) { remove(b); rename(path, b); }
    if (nes_save_state_ex(n, path, h, sizeof *h) == 0) return 0;
    if (had) rename(b, path);                     /* failed: put the previous one back */
    return -1;
}

static void count_grid(const uint8_t *ram, uint8_t *cleared, uint8_t *nodes) {
    int c = 0, k = 0;
    for (int i = 0; i < 0x20; i++) {
        uint8_t v = ram[GRID + i];
        if (v == 0xF0) c++;
        if (v != 0xFF) k++;
    }
    *cleared = (uint8_t)c; *nodes = (uint8_t)k;
}

/* island first, then cleared nodes */
static int progress_cmp(int i1, int c1, int i2, int c2) {
    if (i1 != i2) return i1 < i2 ? -1 : 1;
    return c1 < c2 ? -1 : c1 > c2;
}

static void capture_thumb(SaveRun *r, const NES *n) {   /* 256x240 -> 64x60, each pixel the mean of a 4x4 block */
    for (int y = 0; y < SF_THUMB_H; y++)
        for (int x = 0; x < SF_THUMB_W; x++) {
            unsigned rr = 0, gg = 0, bb = 0;
            for (int dy = 0; dy < 4; dy++)
                for (int dx = 0; dx < 4; dx++) {
                    uint32_t c = n->framebuffer[(y * 4 + dy) * 256 + x * 4 + dx];
                    rr += (c >> 16) & 0xFF; gg += (c >> 8) & 0xFF; bb += c & 0xFF;
                }
            r->thumb[y * SF_THUMB_W + x] = 0xFF000000u | (rr / 16) << 16 | (gg / 16) << 8 | (bb / 16);
        }
    r->have_thumb = 1;
}

static void reset_run(SaveRun *r, const char *path) {
    memset(r, 0, sizeof *r);
    snprintf(r->path, sizeof r->path, "%s", path);
    r->linked = 1;
}

void sf_link_new(SaveRun *r, const char *path) { reset_run(r, path); }

int sf_link_continue(SaveRun *r, const char *path, NES *n) {
    SaveHeader h;
    if (sf_load(path, n, &h)) return -1;
    reset_run(r, path);
    r->h = h;
    return 0;
}

int sf_link_existing(SaveRun *r, const char *path) {
    SaveHeader h;
    if (sf_read_header(path, &h)) return -1;
    reset_run(r, path);
    r->h = h;
    return 0;
}

void sf_unlink(SaveRun *r) { r->linked = 0; }

static int autosave(SaveRun *r, NES *n, int experimental) {
    const uint8_t *ram = n->ram;
    SaveHeader h = r->h;
    h.magic = SF_MAGIC; h.version = SF_VERSION;
    if (experimental) h.flags |= SF_FLAG_EXPERIMENTAL;
    h.island = ram[RAM_ISLAND];
    count_grid(ram, &h.cleared, &h.nodes);
    h.lives = ram[RAM_LIVES];
    if (h.island != h.island_ref) {               /* the first save on this island: what a game over gives back */
        memcpy(h.island_items, ram + RAM_ITEMS, 5);
        h.island_lives = ram[RAM_LIVES];
        h.island_ref = h.island;
    }
    h.play_seconds += r->frames / 60;
    r->frames %= 60;
    h.saved_at = (int64_t)time(NULL);
    memcpy(h.progress, ram + 0x700, sizeof h.progress);
    memcpy(h.grid, ram + GRID, sizeof h.grid);
    if (!r->have_thumb) capture_thumb(r, n);
    memcpy(h.thumb, r->thumb, sizeof h.thumb);
    h.state_size = (uint32_t)nes_state_file_size();
    if (write_file(r->path, &h, n)) return SF_SAVE_FAILED;
    r->h = h;
    r->armed = 0;
    r->have_thumb = 0;
    return SF_SAVED;
}

int sf_tick(SaveRun *r, NES *n, int experimental) {
    if (!r->linked) return 0;
    uint8_t *ram = n->ram;
    int st = ram[RAM_STATE], sub = ram[RAM_SUBSTATE], res = 0;
    r->frames++;

    if (st == STATE_DEATH && ram[RAM_LIVES] == 0) r->gameover = 1;
    if (st != 1) { r->stable = 0; return 0; }

    if (r->gameover) {                            /* continued after a game over: the island's items and lives back */
        r->gameover = 0;
        if (r->h.island_ref && ram[RAM_ISLAND] == r->h.island_ref) {
            for (int i = 0; i < 5; i++)
                if (ram[RAM_ITEMS + i] < r->h.island_items[i]) ram[RAM_ITEMS + i] = r->h.island_items[i];
            if (ram[RAM_LIVES] < r->h.island_lives) ram[RAM_LIVES] = r->h.island_lives;   /* never below the 3 given */
            res = SF_RESTORED;
        }
    }

    if ((sub == SUB_MAP_A || sub == SUB_MAP_B) && ram[RAM_AREA] >= FIRST_MAP_AREA) capture_thumb(r, n);

    uint8_t cleared, nodes;
    count_grid(ram, &cleared, &nodes);
    int c = progress_cmp(ram[RAM_ISLAND], cleared, r->h.island, r->h.cleared);
    if (c > 0) r->armed = 1;

    if (sub == SUB_ITEMS) {
        if (c < 0 && r->h.island) { sf_unlink(r); return res; }   /* less than the file has: another game (START) */
        if (++r->stable == STABLE_FRAMES && r->armed) return autosave(r, n, experimental);
    } else r->stable = 0;
    return res;
}


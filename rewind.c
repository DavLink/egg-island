/* Rewind: a ring of machine snapshots, one per played frame, popped while the rewind key is held.
 * A snapshot is the emulated machine plus the widescreen state (nes_snapshot); the picture is not kept,
 * the front end redraws it by running one frame from the restored state. */
#include "nes.h"
#include "rewind.h"
#include <stdlib.h>

static uint8_t *ring;        /* REWIND_FRAMES snapshots of snap_size bytes */
static size_t snap_size;
static int head, count;      /* next slot to write, snapshots held */

int rewind_init(void) {
    if (ring) return 0;
    snap_size = nes_snapshot_size();
    ring = malloc(snap_size * REWIND_FRAMES);
    return ring ? 0 : -1;
}

void rewind_free(void) { free(ring); ring = NULL; head = count = 0; }
void rewind_clear(void) { head = count = 0; }
int rewind_available(void) { return count; }

void rewind_push(const NES *n) {
    if (!ring) return;
    nes_snapshot(n, ring + (size_t)head * snap_size);
    head = (head + 1) % REWIND_FRAMES;
    if (count < REWIND_FRAMES) count++;
}

int rewind_pop(NES *n) {
    if (!ring || count == 0) return 0;
    head = (head + REWIND_FRAMES - 1) % REWIND_FRAMES;
    count--;
    nes_restore(n, ring + (size_t)head * snap_size);
    return 1;
}

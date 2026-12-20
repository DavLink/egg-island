#ifndef REWIND_H
#define REWIND_H
#include "nes.h"

#define REWIND_FRAMES 1200   /* 20 s at 60 frames per second */

int  rewind_init(void);          /* allocates the ring once; 0 = ok */
void rewind_free(void);
void rewind_clear(void);         /* forget the history (new game, reset, state loaded) */
void rewind_push(const NES *n);  /* after every played frame */
int  rewind_pop(NES *n);         /* restores the newest snapshot; 0 when there is none left */
int  rewind_available(void);

#endif

/* Self-update from the GitHub releases of DavLink/egg-island (see update.c).
 *
 * update_start() checks for a newer release on a background thread and stops there: nothing is downloaded until
 * the player confirms and update_install() is called. The menu polls update_state() every frame. */
#ifndef UPDATE_H
#define UPDATE_H

typedef enum {
    UP_IDLE,         /* not checked yet */
    UP_CHECKING,
    UP_LATEST,       /* this is the newest release */
    UP_AVAILABLE,    /* a newer release exists: update_version() names it; waiting for the player */
    UP_DOWNLOADING,  /* downloading and installing it */
    UP_READY,        /* installed: restart to use it */
    UP_FAILED,       /* update_error() says why */
    UP_DEV           /* a development build: no updates */
} UpdateState;

void update_cleanup(void);                  /* at startup: remove what a finished update left behind */
void update_start(const char *version);     /* check for a newer release (background) */
void update_install(void);                  /* download and install the release found (background) */
UpdateState update_state(void);
const char *update_version(void);           /* "1.0.4" once found */
const char *update_error(void);             /* reason of UP_FAILED */
int update_restart(void);                   /* start the new program; 1 if it started (then quit) */

#endif

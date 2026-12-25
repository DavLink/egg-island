/* Launcher and pause menu of the SDL front end: an "Aero" glass UI drawn with SDL_Renderer.
 * Immediate mode: menu_event() collects input, menu_draw() draws the whole menu and returns what was clicked. */
#ifndef MENU_H
#define MENU_H
#include <SDL.h>

typedef struct {
    int widescreen;     /* 0 the NES's picture, 1 16:10 (384x240), 2 auto: as wide as the window needs (272 to 470) */
    int scale;          /* window size: 2..4 x the picture */
    int fullscreen;
    int filter;         /* pixel scaling: 0 sharp (integer), 1 stretch, 2 smooth */
    int vsync;
    int sound;
    int volume;         /* 0..100 */
    int flicker;        /* 1 = original 8-sprites-per-line limit */
    int inf_energy;     /* gameplay options (change the original game): energy bars don't drain */
    int inf_lives;      /*   lives are never lost */
    int big_inventory;  /*   up to 99 of each item instead of 9 */
    int start_items;    /*   start with 9 of each item (new game, after a game over) */
    int all_stages;     /* experimental: visit every stage (the boss runs from the route until last) */
    int skip_eggs;      /* experimental: skip the egg room after a stage */
    int egg_choice;     /* the egg taken then: 0-7 = 1st-8th, 8 = random */
    int no_slowdown;    /* gameplay: extra CPU time each frame, so busy scenes don't slow down (always on in widescreen) */
    int rewind;         /* hold Backspace / LB to go back up to 20 s */
    int show_fps;       /* frame counter in the corner while playing */
    int lang;           /* launcher language: 0 English, 1 Spanish */
    int fix_vscroll;    /* 4:3: redraw the half-drawn top/bottom rows while scrolling vertically (always on in widescreen) */
    int last_wide;      /* 1 or 2: the format the widescreen hotkey turns on */
    int save_files;     /* three save files in the launcher, saved after every stage; kinder game over */
} Settings;

#define MENU_BTN_COUNT 8   /* NES buttons in $4016 order: A B Select Start Up Down Left Right */

/* hotkeys while playing; each has a key and a gamepad button (-1 = none). Rewind and fast forward are held. */
enum { HK_PAUSE, HK_SAVE, HK_LOAD, HK_RESET, HK_WIDESCREEN, HK_FLICKER, HK_FPS, HK_FULLSCREEN, HK_REWIND, HK_FAST, HK_COUNT };
/* Gamepad: everything is fixed (D-pad, A/B jump, X/Y attack, Start, Back = Select, Guide or Back + Start = pause)
 * except the shoulder buttons and the stick clicks, which can be given to these hotkeys. Pause is fixed on the
 * keyboard too (Esc). */
#define HK_HAS_PAD(i) ((i) == HK_SAVE || (i) == HK_LOAD || (i) == HK_REWIND || (i) == HK_FAST)
#define PAD_FREE(b) ((b) == SDL_CONTROLLER_BUTTON_LEFTSHOULDER || (b) == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER || \
                     (b) == SDL_CONTROLLER_BUTTON_LEFTSTICK || (b) == SDL_CONTROLLER_BUTTON_RIGHTSTICK)

typedef enum {
    MA_NONE,
    MA_PLAY, MA_CONTINUE, MA_CHOOSE_ROM, MA_EXIT,                              /* launcher */
    MA_RESUME, MA_SAVE_STATE, MA_LOAD_STATE, MA_RESET_GAME, MA_QUIT_TO_LAUNCHER, /* pause */
    MA_SETTINGS,        /* a setting in *set changed: apply and save it */
    MA_KEYS,            /* keymap changed: save it */
    MA_RESET_KEYS, MA_RESET_SETTINGS,
    MA_SEARCH_UPDATES, MA_INSTALL_UPDATE, MA_RESTART,  /* launcher: self-update (update.c) */
    MA_RESUME_SESSION,  /* launcher: continue the game that was interrupted */
    MA_FILE_PLAY, MA_FILE_UNDO, MA_FILE_DELETE   /* launcher: save file *file_sel (0-2) */
} MenuAction;

#define MENU_FILES 3
typedef struct {                /* a save file as the launcher shows it */
    int state;                  /* 0 empty, 1 a game, 2 can't be loaded (another version of Egg Island) */
    int island, lives, cleared, nodes, experimental, has_backup;
    unsigned play_minutes;
    char when[32];              /* "24 Dec, 21:40" */
    const unsigned *thumb;      /* 64x60 pixels, 0xAARRGGBB, or NULL */
    unsigned gen;               /* changes when the picture changes */
} FileCard;

typedef struct {
    int paused;                 /* 0: launcher before play, 1: pause overlay during play */
    int rom_ok;
    const char *rom_path;       /* "" if none */
    const char *rom_error;      /* why the last file was refused, or NULL */
    int has_state;
    const char *state_time;     /* when the save state was written, e.g. "14 Dec, 21:40" */
    int gamepad;                /* a controller is connected */
    const char *version;
    Settings *set;
    SDL_Keycode *keymap;        /* MENU_BTN_COUNT entries */
    int has_session;            /* an interrupted game can be resumed (<rom>.session) */
    const char *session_time;   /* when it was last written */
    int *padmap;                /* MENU_BTN_COUNT gamepad buttons (SDL_GameControllerButton, -1 none) */
    SDL_Keycode *hotkeys;       /* HK_COUNT keys (SDLK_UNKNOWN none) */
    int *hotpad;                /* HK_COUNT gamepad buttons (-1 none) */
    const FileCard *files;      /* MENU_FILES */
    int linked_file;            /* 1-3: the game being played saves into that file, 0 none */
    int last_file;              /* 1-3: the file played last, 0 none */
    int *file_sel;              /* out: the file of MA_FILE_* */
} MenuModel;

int  menu_init(SDL_Renderer *ren);  /* 0 if menus can't be drawn on this platform (no text renderer) */
void menu_open(int paused);         /* the menu appears: reset focus */
MenuAction menu_event(MenuModel *m, const SDL_Event *e);
/* Draws the menu over the whole output. frame/src/dst: the frozen game picture behind the pause menu (or NULL). */
MenuAction menu_draw(MenuModel *m, SDL_Renderer *ren, SDL_Texture *frame, const SDL_Rect *src, const SDL_Rect *dst);
/* One line of text in a dark box at output pixel (x, y), over the game picture (the FPS counter). */
void menu_draw_osd(SDL_Renderer *ren, int x, int y, const char *s);
void menu_quit(void);
void menu_window_icon(SDL_Window *win);   /* the egg logo as the window icon (no-op without the pictures) */
const char *menu_tr(const char *s);       /* a menu string in the launcher's language ("File %d saved") */

#endif

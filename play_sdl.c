/* Portable front end (SDL2): launcher and pause menu, keyboard + gamepad, remappable keys, audio, save states.
 *
 *   EggIsland [ROM] [--config FILE]
 *
 * It opens on the launcher (menu.c): pick the ROM once (file dialog or drag and drop; remembered in
 * egg_island.ini), change settings, Play / Continue from the save state. Esc during play pauses and opens the
 * same menu over the frozen picture (gamepad: Guide, or Back + Start).
 * Settings and key bindings live in egg_island.cfg (the one in the current folder if there is one, else the
 * settings folder, or --config FILE); the launcher rewrites it when something changes. The settings folder is
 * the program's folder on Windows and ~/.local/share/EggIsland/ elsewhere (an AppImage or a system install
 * can't write next to the program). Lines:
 *   up=W  down=S  left=A  right=D  a=K  b=L  start=Return  select=Right Shift   (SDL key names)
 *   widescreen=off|16:10|auto  widescreen_hotkey=16:10|auto  scale=3  fullscreen=0  filter=sharp|stretch|smooth  vsync=1  sound=1  volume=100  sprite_flicker=0  fix_slowdown=1
 * Save files (option, off by default): three games in <rom>.save1..3, saved by themselves after every stage
 * (savefile.c); the launcher shows them in place of Play Game. Separate from the save state and the session.
 * Hotkeys while playing: F5 save state, F9 load state, F6 FPS counter, F7 8-sprite limit, F8 widescreen, F11 fullscreen,
 *   F2 reset, Esc pause menu, Backspace (hold) rewind, Tab (hold) fast forward. Arrows are always a second D-pad.
 * Gamepad: D-pad / left stick, A or B face buttons = A, X or Y = B, Start, Back = Select.
 * Where the menu can't be drawn (a build without a text renderer) it starts the game directly and Esc quits.
 * Built with -DRECOMP it runs the recompiled core, otherwise the interpreter (release build). */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "nes.h"
#include "menu.h"
#include "update.h"
#include "rewind.h"
#include "savefile.h"

#ifndef EGG_VERSION
#define EGG_VERSION "dev"
#endif
#define SAMPLE_RATE   44100
#define FRAME_TIME    (1.0 / 60.0988)         /* NTSC frame rate */
#define STICK_DEAD    16000                   /* left stick threshold for the D-pad */

static NES nes;
static uint32_t wide_buf[WS_WIDTH_MAX * 240], ws_line_buf[WS_WIDTH_MAX * 240];
static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioDeviceID dev;
static int audio_started;

/* the original 8-sprites-per-line flicker is off unless the player turns it on */
static const Settings default_settings = { 0, 3, 0, 0, 1, 1, 100, 0, 0, 0, 0, 0, 0, 0, 8, 1, 0, 0, 0, 1, 2, 0 };  /* the fixes start on; F8: auto */
static Settings set, applied;                 /* wanted, and what the window/NES currently have */
static char cfg_path[1100], ini_path[1100], rom[1024], rom_err[200], state_path[1100], state_time[64];
static char session_path[1100], session_time[64];   /* <rom>.session: the game in progress, kept by itself */
static int has_session;
static int rom_ok, has_state;
/* save files: paths, what the launcher shows, and the game being played into one of them */
static char file_path[SF_COUNT][1100];
static SaveHeader file_head[SF_COUNT];
static FileCard file_card[SF_COUNT];
static unsigned file_gen;
static SaveRun run;
static int last_file, session_file, file_sel;   /* 1-3, 0 none: played last / the session's file (in the config) */
static int run_file;                            /* 1-3: the file run saves into */

#ifdef RECOMP
void recomp_exec(NES *n, uint64_t until);
void recomp_on_fallback(NES *n) { (void)n; }
static void run_recomp(NES *n, uint64_t until) {
    while (n->cycles < until) {
        if (n->nmi_pending) { n->nmi_pending = 0; cpu_nmi(n); continue; }
        if (n->irq_pending && !(n->p & 0x04)) { cpu_irq(n); continue; }
        recomp_exec(n, until);
    }
}
#endif

/* ---- input -------------------------------------------------------------------------------------------- */

/* NES pad bits as read by the game ($4016 order: A B Select Start Up Down Left Right) */
enum { BTN_A, BTN_B, BTN_SELECT, BTN_START, BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_COUNT };
static const char *btn_names[BTN_COUNT] = { "a", "b", "select", "start", "up", "down", "left", "right" };
static const SDL_Keycode default_keymap[BTN_COUNT] = { SDLK_l, SDLK_k, SDLK_RSHIFT, SDLK_RETURN,
                                                       SDLK_w, SDLK_s, SDLK_a, SDLK_d };
static SDL_Keycode keymap[BTN_COUNT];
/* gamepad: the face buttons are fixed (A or B jumps, X or Y attacks); the rest can be rebound */
static const int default_padmap[BTN_COUNT] = { -1, -1,
                                               SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_START,
                                               SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
                                               SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT };
static int padmap[BTN_COUNT];
static const char *hk_names[HK_COUNT] = { "pause", "save_state", "load_state", "reset", "widescreen",
                                          "sprite_flicker", "fps", "fullscreen", "rewind", "fast_forward" };
static const SDL_Keycode default_hotkeys[HK_COUNT] = { SDLK_ESCAPE, SDLK_F5, SDLK_F9, SDLK_F2, SDLK_F8,
                                                       SDLK_F7, SDLK_F6, SDLK_F11, SDLK_BACKSPACE, SDLK_TAB };
/* on the gamepad: RB save state, R3 load state, LB rewind; Guide (or Back + Start) always pauses */
static const int default_hotpad[HK_COUNT] = { -1, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSTICK,
                                              -1, -1, -1, -1, -1, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, -1 };
static SDL_Keycode hotkeys[HK_COUNT];
static int hotpad[HK_COUNT];
static int keys_version;                          /* 2: the config already has the L-jump / K-attack defaults */
static void default_bindings(void) {
    memcpy(keymap, default_keymap, sizeof keymap);
    memcpy(padmap, default_padmap, sizeof padmap);
    memcpy(hotkeys, default_hotkeys, sizeof hotkeys);
    memcpy(hotpad, default_hotpad, sizeof hotpad);
}

static uint8_t read_gamepad(SDL_GameController *gc) {
    uint8_t b = 0;
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A) || SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B))
        b |= 1 << BTN_A;
    if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X) || SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y))
        b |= 1 << BTN_B;
    for (int i = BTN_SELECT; i < BTN_COUNT; i++)
        if (padmap[i] >= 0 && SDL_GameControllerGetButton(gc, (SDL_GameControllerButton)padmap[i])) b |= 1 << i;
    int x = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
    int y = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
    if (x < -STICK_DEAD) b |= 1 << BTN_LEFT;
    if (x > STICK_DEAD) b |= 1 << BTN_RIGHT;
    if (y < -STICK_DEAD) b |= 1 << BTN_UP;
    if (y > STICK_DEAD) b |= 1 << BTN_DOWN;
    return b;
}

static uint8_t read_pad(SDL_GameController *gc) {
    const Uint8 *ks = SDL_GetKeyboardState(NULL);
    uint8_t b = 0;
    for (int i = 0; i < BTN_COUNT; i++)
        if (keymap[i] != SDLK_UNKNOWN && ks[SDL_GetScancodeFromKey(keymap[i])]) b |= 1 << i;
    /* the arrow keys always work as a second D-pad */
    if (ks[SDL_SCANCODE_UP]) b |= 1 << BTN_UP;
    if (ks[SDL_SCANCODE_DOWN]) b |= 1 << BTN_DOWN;
    if (ks[SDL_SCANCODE_LEFT]) b |= 1 << BTN_LEFT;
    if (ks[SDL_SCANCODE_RIGHT]) b |= 1 << BTN_RIGHT;
    if (gc) b |= read_gamepad(gc);
    if ((b & 0x30) == 0x30) b &= ~0x30;              /* no impossible Up+Down / Left+Right */
    if ((b & 0xC0) == 0xC0) b &= ~0xC0;
    return b;
}

/* ---- settings file ------------------------------------------------------------------------------------ */

static const char *filter_names[3] = { "sharp", "stretch", "smooth" };

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static const char *wide_names[3] = { "off", "16:10", "auto" };
static int parse_wide(const char *v) {               /* by name; 0 and 1 are from before auto */
    for (int i = 0; i < 3; i++) if (!SDL_strcasecmp(v, wide_names[i])) return i;
    return atoi(v) != 0;
}

static void parse_setting(const char *k, const char *v) {
    int n = atoi(v);
    for (int i = 0; i < BTN_COUNT; i++)
        if (!SDL_strcasecmp(k, btn_names[i])) {
            SDL_Keycode key = SDL_GetKeyFromName(v);
            if (key != SDLK_UNKNOWN) keymap[i] = key;
            else fprintf(stderr, "config: unknown key name '%s'\n", v);
            return;
        }
    if (!SDL_strncasecmp(k, "pad_", 4) || !SDL_strncasecmp(k, "key_", 4)) {   /* gamepad buttons and hotkeys */
        int pad = (k[0] | 32) == 'p';
        int b = !SDL_strcasecmp(v, "none") ? -1 : SDL_GameControllerGetButtonFromString(v);
        if (!PAD_FREE(b)) b = -1;                    /* only LB, RB, L3 and R3 can be assigned */
        SDL_Keycode key = !SDL_strcasecmp(v, "none") ? SDLK_UNKNOWN : SDL_GetKeyFromName(v);
        for (int i = 0; i < BTN_COUNT; i++)
            if (pad && !SDL_strcasecmp(k + 4, btn_names[i])) return;   /* the NES buttons are fixed on a gamepad */
        for (int i = 0; i < HK_COUNT; i++)
            if (!SDL_strcasecmp(k + 4, hk_names[i]) && i != HK_PAUSE) {   /* pause is fixed: Esc / Guide */
                if (pad) { if (HK_HAS_PAD(i)) hotpad[i] = b; }
                else if (key != SDLK_UNKNOWN || !SDL_strcasecmp(v, "none")) hotkeys[i] = key;
                return;
            }
        return;
    }
    if (!SDL_strcasecmp(k, "keys_version")) { keys_version = n; return; }
    if (!SDL_strcasecmp(k, "widescreen")) { set.widescreen = parse_wide(v); if (set.widescreen) set.last_wide = set.widescreen; }
    else if (!SDL_strcasecmp(k, "widescreen_hotkey")) { if (parse_wide(v)) set.last_wide = parse_wide(v); }
    else if (!SDL_strcasecmp(k, "scale")) set.scale = clamp(n, 2, 4);
    else if (!SDL_strcasecmp(k, "fullscreen")) set.fullscreen = n != 0;
    else if (!SDL_strcasecmp(k, "vsync")) set.vsync = n != 0;
    else if (!SDL_strcasecmp(k, "sound")) set.sound = n != 0;
    else if (!SDL_strcasecmp(k, "volume")) set.volume = clamp(n, 0, 100);
    else if (!SDL_strcasecmp(k, "sprite_flicker")) set.flicker = n != 0;
    else if (!SDL_strcasecmp(k, "infinite_energy")) set.inf_energy = n != 0;
    else if (!SDL_strcasecmp(k, "infinite_lives")) set.inf_lives = n != 0;
    else if (!SDL_strcasecmp(k, "large_inventory")) set.big_inventory = n != 0;
    else if (!SDL_strcasecmp(k, "start_with_9_items")) set.start_items = n != 0;
    else if (!SDL_strcasecmp(k, "visit_every_stage")) set.all_stages = n != 0;
    else if (!SDL_strcasecmp(k, "skip_egg_room")) set.skip_eggs = n != 0;
    else if (!SDL_strcasecmp(k, "fix_slowdown")) set.no_slowdown = n != 0;
    else if (!SDL_strcasecmp(k, "fix_scroll_glitches")) set.fix_vscroll = n != 0;
    else if (!SDL_strcasecmp(k, "no_slowdown")) {}  /* before the Fixes tab it was off by default: ignored, so it starts on */
    else if (!SDL_strcasecmp(k, "rewind")) set.rewind = n != 0;
    else if (!SDL_strcasecmp(k, "show_fps")) set.show_fps = n != 0;
    else if (!SDL_strcasecmp(k, "language")) set.lang = !SDL_strcasecmp(v, "es");
    else if (!SDL_strcasecmp(k, "save_files")) set.save_files = n != 0;
    else if (!SDL_strcasecmp(k, "last_file")) last_file = clamp(n, 0, SF_COUNT);
    else if (!SDL_strcasecmp(k, "session_file")) session_file = clamp(n, 0, SF_COUNT);
    else if (!SDL_strcasecmp(k, "egg_choice")) set.egg_choice = n >= 1 && n <= 8 ? n - 1 : 8;   /* 1-8 or random */
    else if (!SDL_strcasecmp(k, "flicker")) {}      /* 1.0.x always saved flicker=1: ignored, so it starts off */
    else if (!SDL_strcasecmp(k, "filter")) {
        for (int i = 0; i < 3; i++) if (!SDL_strcasecmp(v, filter_names[i])) set.filter = i;
    } else fprintf(stderr, "config: unknown setting '%s'\n", k);
}

static void load_config(void) {
    FILE *f = fopen(cfg_path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '='), *nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        parse_setting(line, eq + 1);
    }
    fclose(f);
}

static void save_config(void) {
    FILE *f = fopen(cfg_path, "w");
    if (!f) return;
    fprintf(f, "# Egg Island settings, rewritten by the launcher. Key names as SDL understands them "
               "(W, Return, Right Shift, Space, Left Ctrl, ...).\n");
    fprintf(f, "keys_version=2\n");
    for (int i = 0; i < BTN_COUNT; i++)
        fprintf(f, "%s=%s\n", btn_names[i], keymap[i] == SDLK_UNKNOWN ? "none" : SDL_GetKeyName(keymap[i]));
    fprintf(f, "# hotkeys (none = no binding); pause is always Esc / Guide; gamepad: LB RB L3 R3 only\n");
    for (int i = 1; i < HK_COUNT; i++) {          /* not HK_PAUSE: fixed */
        const char *b = hotpad[i] >= 0 ? SDL_GameControllerGetStringForButton((SDL_GameControllerButton)hotpad[i]) : NULL;
        fprintf(f, "key_%s=%s\n", hk_names[i], hotkeys[i] == SDLK_UNKNOWN ? "none" : SDL_GetKeyName(hotkeys[i]));
        if (HK_HAS_PAD(i)) fprintf(f, "pad_%s=%s\n", hk_names[i], b ? b : "none");
    }
    fprintf(f, "widescreen=%s\nwidescreen_hotkey=%s\nscale=%d\nfullscreen=%d\nfilter=%s\nvsync=%d\nsound=%d\nvolume=%d\nsprite_flicker=%d\n",
            wide_names[set.widescreen], wide_names[set.last_wide], set.scale, set.fullscreen, filter_names[set.filter], set.vsync, set.sound, set.volume,
            set.flicker);
    fprintf(f, "# gameplay options: they change the original game\ninfinite_energy=%d\ninfinite_lives=%d\n"
               "large_inventory=%d\nstart_with_9_items=%d\n", set.inf_energy, set.inf_lives,
            set.big_inventory, set.start_items);
    fprintf(f, "# fixes for the NES's limits (on by default)\nfix_slowdown=%d\nfix_scroll_glitches=%d\n", set.no_slowdown, set.fix_vscroll);
    fprintf(f, "rewind=%d\nshow_fps=%d\nlanguage=%s\n", set.rewind, set.show_fps, set.lang ? "es" : "en");
    fprintf(f, "visit_every_stage=%d\nskip_egg_room=%d\n", set.all_stages, set.skip_eggs);
    if (set.egg_choice < 8) fprintf(f, "egg_choice=%d\n", set.egg_choice + 1);
    else fprintf(f, "egg_choice=random\n");
    fprintf(f, "# save files: autosave after each stage, kinder game over; the file played last, the session's file\n"
               "save_files=%d\nlast_file=%d\nsession_file=%d\n", set.save_files, last_file, session_file);
    fclose(f);
}

/* ---- window and settings ------------------------------------------------------------------------------ */

static int margin_now;                               /* extra pixels on each side of the picture in use, 0 = 4:3 */
static int picture_width(void) { return 256 + 2 * margin_now; }
/* the margin of the chosen format; "auto" sizes the window as 16:10 and then follows the shape it really has */
static int format_margin(void) { return set.widescreen ? WS_MARGIN : 0; }
static int wanted_margin(void) {
    int W, H;
    if (set.widescreen != 2 || SDL_GetRendererOutputSize(ren, &W, &H) || W <= 0 || H <= 0) return format_margin();
    double s = H / 240.0;                            /* the scale that fills the height */
    if (set.filter == 0 && s >= 1) s = (int)((H + 2) / 240);   /* sharp: the whole multiple picture_rect will use */
    return clamp((int)((W / s - 256) / 2 + 0.5), WS_MARGIN_MIN, WS_MARGIN_MAX);
}
/* returns 1 if the width of the picture changed */
static int update_width(void) {
    int m = wanted_margin();
    if (m == margin_now) return 0;
    margin_now = m;
    memset(ws_line_buf, 0, sizeof ws_line_buf);      /* lines of another width would show scrambled */
    ws_enable(&nes, ws_line_buf, m);
    return 1;
}

static void set_title(void) {
    SDL_SetWindowTitle(win, set.widescreen ? "Egg Island - widescreen (not the original game: enemies spawn further out)"
                                           : "Egg Island - original 4:3");
}

/* Window size for the scale setting. The window is DPI-aware (it draws at the display's real resolution), so on
 * a 125% or 150% display "3x" becomes the nearest whole multiple of 3 x that factor (4x, 5x): about the same size
 * on screen as before, still sharp. Window sizes are in points, the picture in pixels. */
static void size_window(void) {
    int ow, oh, ww, wh;
    SDL_GetRendererOutputSize(ren, &ow, &oh);
    SDL_GetWindowSize(win, &ww, &wh);
    double r = ww > 0 ? (double)ow / ww : 1.0;
    int k = (int)(set.scale * r + 0.5);
    if (k < 1) k = 1;
    SDL_SetWindowSize(win, (int)((256 + 2 * format_margin()) * k / r + 0.5), (int)(240 * k / r + 0.5));
}

/* gameplay options: flags read by the game-address patches (ws_patches.txt, ws_hooks.c) */
static void apply_gameplay_options(void) {
    opt_inf_energy = set.inf_energy;
    opt_inf_lives = set.inf_lives;
    opt_big_inventory = set.big_inventory;
    opt_start_items = set.start_items;
    opt_all_stages = set.all_stages;
    opt_skip_eggs = set.skip_eggs;
    opt_egg_choice = set.egg_choice;
}

/* extra CPU lines per frame: widescreen needs them, and "no slowdown" asks for them without widescreen */
static void apply_overclock(void) {
    nes_overclock_lines = (set.widescreen || set.no_slowdown) ? WS_OVERCLOCK_LINES : 0;
    ws_set_fix_vscroll(set.fix_vscroll);
}

/* the rewind history only exists while the option is on (~20 MB) */
static void apply_rewind(void) {
    if (!set.rewind) rewind_free();
    else if (rewind_init()) set.rewind = 0;
}

/* brings the window, renderer and NES options in line with set */
static void apply_settings(void) {
    Settings o = applied;
    update_width();
    if (set.widescreen != o.widescreen) set_title();
    if (!set.widescreen) nes.opt_no_sprite_limit = !set.flicker;   /* in widescreen ws_enable owns it */
    apply_overclock();                                            /* after ws_enable, which sets it too */
    apply_rewind();
    if (set.fullscreen != o.fullscreen) SDL_SetWindowFullscreen(win, set.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    if (!set.fullscreen && (set.scale != o.scale || set.widescreen != o.widescreen || set.fullscreen != o.fullscreen))
        size_window();
    if (set.filter != o.filter) SDL_SetTextureScaleMode(tex, set.filter == 2 ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
    if (set.vsync != o.vsync) SDL_RenderSetVSync(ren, set.vsync);
    apply_gameplay_options();
    applied = set;
}

static void settings_changed(void) { apply_settings(); save_config(); }

/* ---- the ROM and the save state ----------------------------------------------------------------------- */

static void refresh_state_info(void) {
    struct stat st;
    has_state = rom_ok && !stat(state_path, &st);
    if (has_state) strftime(state_time, sizeof state_time, "%d %b, %H:%M", localtime(&st.st_mtime));
    has_session = rom_ok && !stat(session_path, &st);
    if (has_session) strftime(session_time, sizeof session_time, "%d %b, %H:%M", localtime(&st.st_mtime));
    file_gen++;
    for (int i = 0; i < SF_COUNT; i++) {
        FileCard *c = &file_card[i];
        SaveHeader *h = &file_head[i];
        memset(c, 0, sizeof *c);
        if (!rom_ok) continue;
        int r = sf_read_header(file_path[i], h);
        c->state = r == 0 ? 1 : r == -1 ? 0 : 2;
        c->has_backup = sf_has_backup(file_path[i]);
        if (c->state != 1) continue;
        time_t t = (time_t)h->saved_at;
        strftime(c->when, sizeof c->when, "%d %b, %H:%M", localtime(&t));
        c->island = h->island; c->lives = h->lives; c->cleared = h->cleared; c->nodes = h->nodes;
        c->experimental = (h->flags & SF_FLAG_EXPERIMENTAL) != 0;
        c->play_minutes = h->play_seconds / 60;
        c->thumb = h->thumb;
        c->gen = file_gen;
    }
}

static int try_rom(const char *path) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    free(nes.prg); free(nes.chr);
    nes.prg = nes.chr = NULL;
    rom_ok = 0;
    if (nes_load(&nes, p)) {
        snprintf(rom_err, sizeof rom_err, "Not an MMC3 NES ROM");
        return 0;
    }
    if (!nes_is_expected_game(&nes)) {
        snprintf(rom_err, sizeof rom_err, "That ROM is not Adventure Island II (NES)");
        return 0;
    }
    snprintf(rom, sizeof rom, "%s", p);
    snprintf(state_path, sizeof state_path, "%s.state", rom);
    snprintf(session_path, sizeof session_path, "%s.session", rom);
    for (int i = 0; i < SF_COUNT; i++) snprintf(file_path[i], sizeof file_path[i], "%s.save%d", rom, i + 1);
    rom_err[0] = 0;
    rom_ok = 1;
    rom_path_remember(ini_path, rom);
    refresh_state_info();
    return 1;
}

/* a file picked in the launcher: if it's wrong, keep the previous ROM but show why the file was refused */
static void choose_rom(const char *path) {
    char prev[1024], err[200];
    snprintf(prev, sizeof prev, "%s", rom_ok ? rom : "");
    if (try_rom(path) || !prev[0]) return;
    snprintf(err, sizeof err, "%s", rom_err);
    try_rom(prev);
    snprintf(rom_err, sizeof rom_err, "%s", err);
}

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
static int pick_rom(char *path, int size) {
    OPENFILENAMEA o = {0};
    path[0] = 0;
    o.lStructSize = sizeof o;
    o.lpstrFilter = "NES ROM (*.nes)\0*.nes\0All files\0*.*\0";
    o.lpstrFile = path; o.nMaxFile = (DWORD)size;
    o.lpstrTitle = "Egg Island - select your Adventure Island II (NES) ROM";
    o.Flags = OFN_FILEMUSTEXIST;
    return GetOpenFileNameA(&o);
}
#elif defined(__APPLE__)
/* the system file dialog through osascript (fixed command, nothing from the user goes into it) */
static int pick_rom(char *path, int size) {
    path[0] = 0;
    FILE *p = popen("osascript -e 'POSIX path of (choose file with prompt "
                    "\"Egg Island - select your Adventure Island II (NES) ROM\")' 2>/dev/null", "r");
    if (!p) return 0;
    if (!fgets(path, size, p)) path[0] = 0;
    pclose(p);
    path[strcspn(path, "\r\n")] = 0;
    return path[0] != 0;
}
#else
/* no file dialog in SDL2: ask zenity (GTK) or kdialog (KDE) if one is installed; else drag and drop or the
 * command line. Fixed commands, nothing from the user goes into them. */
static int pick_rom(char *path, int size) {
    static const char *const cmds[] = {
        "zenity --file-selection --title='Egg Island - select your Adventure Island II (NES) ROM' "
        "--file-filter='NES ROM (*.nes) | *.nes *.NES' --file-filter='All files | *' 2>/dev/null",
        "kdialog --title 'Egg Island - select your Adventure Island II (NES) ROM' "
        "--getopenfilename . 'NES ROM (*.nes *.NES)' 2>/dev/null",
    };
    static const char *const tools[] = { "zenity", "kdialog" };
    path[0] = 0;
    for (int i = 0; i < 2; i++) {
        char probe[64];
        snprintf(probe, sizeof probe, "command -v %s >/dev/null 2>&1", tools[i]);
        if (system(probe) != 0) continue;
        FILE *p = popen(cmds[i], "r");
        if (!p) continue;
        if (!fgets(path, size, p)) path[0] = 0;
        pclose(p);
        path[strcspn(path, "\r\n")] = 0;
        return path[0] != 0;                         /* the dialog was shown: cancel means no ROM */
    }
    return 0;
}
#endif

static void message(Uint32 flags, const char *text) { SDL_ShowSimpleMessageBox(flags, "Egg Island", text, NULL); }

/* Without the menu: load the ROM given (or remembered, or picked); ask again until it is the right game. */
static int load_rom_with_dialogs(void) {
    if (!rom[0]) rom_path_recall(ini_path, rom, sizeof rom);
    for (;;) {
        FILE *t = rom[0] ? fopen(rom, "rb") : NULL;
        if (t) fclose(t);
        else if (!pick_rom(rom, sizeof rom)) {
            message(SDL_MESSAGEBOX_ERROR, "No ROM selected. Drag your Adventure Island II (NES) ROM onto "
                                          "EggIsland, or pass its path as an argument.");
            return 0;
        }
        if (try_rom(rom)) return 1;
        message(SDL_MESSAGEBOX_WARNING, "That file is not an Adventure Island II (NES) ROM. Please pick your ROM.");
        rom[0] = 0;
    }
}

/* ---- output ------------------------------------------------------------------------------------------- */

static int frame_w = 256;                     /* width of the picture last uploaded to tex */

static SDL_Rect picture_rect(int w) {
    int W, H;
    SDL_GetRendererOutputSize(ren, &W, &H);
    SDL_Rect d;
    /* a pixel or two short of a whole multiple (points rounded to pixels) still counts: the edge is cropped */
    int k = (W + 2) / w < (H + 2) / 240 ? (W + 2) / w : (H + 2) / 240;
    if (set.filter == 0 && k >= 1) { d.w = w * k; d.h = 240 * k; }    /* sharp: whole multiples only */
    else {
        double s = (double)W / w < (double)H / 240 ? (double)W / w : (double)H / 240;
        d.w = (int)(w * s); d.h = (int)(240 * s);
    }
    d.x = (W - d.w) / 2; d.y = (H - d.h) / 2;
    return d;
}

static void upload_frame(void) {
    SDL_Rect src = { 0, 0, 256, 240 };
    if (set.widescreen) {
        memcpy(wide_buf, ws_line_buf, sizeof wide_buf);  /* margins and margin sprites are drawn during the frame */
        src.w = picture_width();
        SDL_UpdateTexture(tex, &src, wide_buf, src.w * 4);
    } else SDL_UpdateTexture(tex, &src, nes.framebuffer, 256 * 4);
    frame_w = src.w;
}

/* ---- FPS counter (F6 or the General tab) ---------------------------------------------------------------
 * Two numbers, each counted over the last second:
 *   fps:  frames actually shown in the window (the PC keeping up; below 60 = stutter)
 *   game: frames in which the game finished its work before the next NMI, i.e. its main loop was idle at
 *         $E0B5-$E0CD (the same test as the verification checkpoints). Below 60 = the game itself slows down,
 *         as on a real NES; screen transitions and deaths count here too, since the game is busy then. */
static int use_menu;                    /* defined with the front-end state below */
static int fps_shown, fps_idle;
static Uint64 fps_t0;
static char fps_text[64];
static void fps_nmi(NES *n) { if (n->pc >= 0xE0B5 && n->pc <= 0xE0CD) fps_idle++; }
static void fps_tick(void) {
    Uint64 now = SDL_GetPerformanceCounter(), f = SDL_GetPerformanceFrequency();
    if (!fps_t0) { fps_t0 = now; fps_shown = fps_idle = 0; }
    fps_shown++;
    if (now - fps_t0 >= f) {
        double sec = (double)(now - fps_t0) / f;
        snprintf(fps_text, sizeof fps_text, "%.0f fps  \xC2\xB7  game %.0f", fps_shown / sec, fps_idle / sec);
        fps_shown = fps_idle = 0; fps_t0 = now;
    }
}

/* The width changed in the pause menu: show the frozen moment at the new width. Two frames ahead (the second has the
 * objects outside the NES picture) and back again, so the game stays where it was. */
static void redraw_paused(void) {
    uint8_t *snap = malloc(nes_snapshot_size());
    if (!snap) return;
    nes_snapshot(&nes, snap);
    for (int i = 0; i < 2; i++) nes_run_frame(&nes);
    nes_restore(&nes, snap);
    nes.apu.buf_len = 0;
    free(snap);
    upload_frame();
}

/* a short message over the game ("File 1 saved"), for about 2 s */
static char osd_text[96];
static int osd_frames;
static void osd(const char *fmt, int n) {
    snprintf(osd_text, sizeof osd_text, use_menu ? menu_tr(fmt) : fmt, n);
    osd_frames = 120;
    if (!use_menu) SDL_SetWindowTitle(win, osd_text);
}

static void present_game(void) {
    SDL_Rect src = { 0, 0, frame_w, 240 }, dst = picture_rect(frame_w);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, &src, &dst);
    if (set.show_fps) {
        nmi_trace = fps_nmi;
        fps_tick();
        if (fps_text[0]) {
            if (use_menu) menu_draw_osd(ren, dst.x + 8, dst.y + 8, fps_text);
            else SDL_SetWindowTitle(win, fps_text);
        }
    } else { nmi_trace = NULL; fps_t0 = 0; fps_text[0] = 0; }
    if (osd_frames > 0) {
        osd_frames--;
        if (use_menu) menu_draw_osd(ren, dst.x + 8, dst.y + 8 + (set.show_fps && fps_text[0] ? 30 : 0), osd_text);
    }
    SDL_RenderPresent(ren);
}

/* ---- debug recording (--debug) -------------------------------------------------------------------------
 * egg_debug.log in the settings folder: the display/renderer at start, then one line per game frame (timings
 * and camera). The last DBG_FRAMES pictures, exactly as presented, stay in memory; F12 writes them to
 * egg_debug_frames/ as PPM images. Used to diagnose scrolling, stutter and tearing reports. */
#define DBG_FRAMES 180
static FILE *dbg;
static char dbg_dir[1100];
static uint32_t (*dbg_ring)[WS_WIDTH_MAX * 240];
static int dbg_w[DBG_FRAMES];
static long dbg_frame, dbg_fno[DBG_FRAMES];
static double dbg_last_present;

#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif

static void debug_open(const char *base) {
    char path[1200];
    snprintf(dbg_dir, sizeof dbg_dir, "%s", base);
    snprintf(path, sizeof path, "%segg_debug.log", base);
    dbg = fopen(path, "w");
    dbg_ring = calloc(DBG_FRAMES, sizeof *dbg_ring);
    if (!dbg || !dbg_ring) { if (dbg) fclose(dbg); dbg = NULL; return; }
    SDL_DisplayMode dm;
    int di = SDL_GetWindowDisplayIndex(win);
    if (!SDL_GetCurrentDisplayMode(di, &dm))
        fprintf(dbg, "display %d: %dx%d @ %d Hz\n", di, dm.w, dm.h, dm.refresh_rate);
    SDL_RendererInfo ri;
    if (!SDL_GetRendererInfo(ren, &ri))
        fprintf(dbg, "renderer %s, vsync flag %d\n", ri.name, !!(ri.flags & SDL_RENDERER_PRESENTVSYNC));
    int ww, wh, ow, oh;
    SDL_GetWindowSize(win, &ww, &wh); SDL_GetRendererOutputSize(ren, &ow, &oh);
    fprintf(dbg, "window %dx%d points, %dx%d pixels; widescreen %d scale %d filter %s vsync %d fullscreen %d\n",
            ww, wh, ow, oh, set.widescreen, set.scale, filter_names[set.filter], set.vsync, set.fullscreen);
    fprintf(dbg, "frame  t_ms  run_ms  present_ms  since_last_present_ms  cam_x  cam_y  lock  mode  pad\n");
    fflush(dbg);
}

/* after each presented game frame: t0..t2 = frame start, after emulation, after present (seconds) */
static void debug_frame(double t0, double t1, double t2, int m) {
    if (!dbg) return;
    int slot = (int)(dbg_frame % DBG_FRAMES);
    memcpy(dbg_ring[slot], frame_w == 256 ? nes.framebuffer : wide_buf, (size_t)frame_w * 240 * 4);
    dbg_w[slot] = frame_w; dbg_fno[slot] = dbg_frame;
    fprintf(dbg, "%ld %.2f %.2f %.2f %.2f %04X %04X %02X %d %02X\n", dbg_frame, t2 * 1000, (t1 - t0) * 1000,
            (t2 - t1) * 1000, dbg_last_present ? (t2 - dbg_last_present) * 1000 : 0.0,
            nes.ram[0xB2] | nes.ram[0xB3] << 8, nes.ram[0xB4] | nes.ram[0xB5] << 8, nes.ram[0xC0], m, nes.pad[0]);
    for (int s = 1; s < 16; s++) {                   /* objects drawn into the margins this frame */
        const struct WsObj *o = &nes.ws_obj_shown[s];
        if (o->drawn && (o->flags & 3) == 3 && (o->x < 0 || o->x > 255))
            fprintf(dbg, "  margin obj slot %d x %d y %d frame %02X flags %02X\n", s, o->x, o->y, o->frame, o->flags);
    }
    dbg_last_present = t2;
    dbg_frame++;
}

static void debug_dump(void) {
    if (!dbg) return;
    char dir[1200], path[1300];
    snprintf(dir, sizeof dir, "%segg_debug_frames", dbg_dir);
    make_dir(dir);
    long first = dbg_frame > DBG_FRAMES ? dbg_frame - DBG_FRAMES : 0;
    for (long f = first; f < dbg_frame; f++) {
        int slot = (int)(f % DBG_FRAMES), w = dbg_w[slot];
        snprintf(path, sizeof path, "%s/frame_%06ld.ppm", dir, f);
        FILE *o = fopen(path, "wb");
        if (!o) continue;
        fprintf(o, "P6\n%d 240\n255\n", w);
        for (int i = 0; i < w * 240; i++) {
            uint32_t c = dbg_ring[slot][i];
            uint8_t rgb[3] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
            fwrite(rgb, 1, 3, o);
        }
        fclose(o);
    }
    fprintf(dbg, "F12: wrote frames %ld-%ld to %s\n", first, dbg_frame - 1, dir);
    fflush(dbg);
    SDL_SetWindowTitle(win, "Egg Island - debug: last 3 seconds saved");
}

static void queue_audio(void) {
    if (!dev) return;
    if (!set.sound) { SDL_ClearQueuedAudio(dev); return; }
    if (SDL_GetQueuedAudioSize(dev) < SAMPLE_RATE / 4 * 2) {         /* keep < 250 ms queued */
        static int16_t scaled[sizeof nes.apu.buf / sizeof nes.apu.buf[0]];
        for (int i = 0; i < nes.apu.buf_len; i++) scaled[i] = (int16_t)(nes.apu.buf[i] * set.volume / 100);
        SDL_QueueAudio(dev, scaled, nes.apu.buf_len * 2);
    }
    /* playback starts once ~3 frames are queued: no underrun crackle at start */
    if (!audio_started && SDL_GetQueuedAudioSize(dev) >= 3 * 735 * 2) { SDL_PauseAudioDevice(dev, 0); audio_started = 1; }
}

static void audio_stop(void) {
    if (dev) { SDL_PauseAudioDevice(dev, 1); SDL_ClearQueuedAudio(dev); }
    audio_started = 0;
}

/* ---- modes -------------------------------------------------------------------------------------------- */

enum { M_LAUNCHER, M_PLAY, M_PAUSE };
static int mode, use_menu;

/* The session: while a game runs, its state is written to <rom>.session every 10 s of play, on pause, when the
 * window loses focus and when the program closes, so a crash, a killed window or a power cut can be resumed from
 * the launcher. It is removed when the game is ended on purpose (Exit game) or a new one starts. */
#define SESSION_FRAMES 600
static int session_frames;
static void session_save(void) {
    if (rom_ok && (mode == M_PLAY || mode == M_PAUSE)) nes_save_state(&nes, session_path);
    session_frames = 0;
}
static void session_drop(void) {
    remove(session_path);
    has_session = 0;
}

/* the game being played saves into file n (1-3), or into none; the config remembers it for the session */
static void link_changed(void) {
    int f = run.linked ? run_file : 0;
    if (f != session_file) { session_file = f; save_config(); }
}
static void unlink_file(void) {
    if (!run.linked) return;
    sf_unlink(&run);
    link_changed();
}

static void start_game(int from_state) {
    unlink_file();
    session_drop();
    audio_stop();
    rewind_clear();
    nes_reset(&nes);
    if (from_state && nes_load_state(&nes, state_path)) SDL_SetWindowTitle(win, "Egg Island - no saved state");
    if (dbg) { fprintf(dbg, "START %s at frame %ld\n", from_state ? "from save state" : "new game", dbg_frame); fflush(dbg); }
    mode = M_PLAY;
}
/* a save file: continue it, or a new game into it when it is empty */
static void start_file(int i) {
    if (i < 0 || i >= SF_COUNT || file_card[i].state == 2) return;
    session_drop();
    audio_stop();
    rewind_clear();
    nes_reset(&nes);
    if (file_card[i].state == 1) {
        if (sf_link_continue(&run, file_path[i], &nes)) {
            nes_reset(&nes);
            sf_unlink(&run);
            SDL_SetWindowTitle(win, "Egg Island - the save file couldn't be read");
        }
    } else sf_link_new(&run, file_path[i]);
    run_file = last_file = i + 1;
    session_file = run.linked ? run_file : 0;
    save_config();
    if (dbg) { fprintf(dbg, "START file %d at frame %ld\n", i + 1, dbg_frame); fflush(dbg); }
    mode = M_PLAY;
}

static void resume_session(void) {
    audio_stop();
    rewind_clear();
    nes_reset(&nes);
    if (nes_load_state(&nes, session_path)) SDL_SetWindowTitle(win, "Egg Island - the session couldn't be read");
    sf_unlink(&run);                                 /* the session's file keeps saving (new and not saved yet: start it) */
    if (session_file >= 1 && session_file <= SF_COUNT) {
        run_file = session_file;
        if (sf_link_existing(&run, file_path[session_file - 1])) sf_link_new(&run, file_path[session_file - 1]);
    }
    session_frames = 0;
    mode = M_PLAY;
}
static void pause_game(void) {
    session_save();
    if (dev) SDL_PauseAudioDevice(dev, 1);
    refresh_state_info();
    menu_open(1);
    mode = M_PAUSE;
}
static void resume_game(void) {
    if (dev && audio_started) SDL_PauseAudioDevice(dev, 0);
    mode = M_PLAY;
}

static void save_state(void) {
    SDL_SetWindowTitle(win, nes_save_state(&nes, state_path) ? "Egg Island - save failed"
                                                              : "Egg Island - state saved (F9 loads)");
    refresh_state_info();
}
static int load_state(void) {
    int bad = nes_load_state(&nes, state_path);
    if (!bad) { rewind_clear(); unlink_file(); }       /* the state may be from any game: no more autosaves */
    if (dbg) { fprintf(dbg, "LOAD state at frame %ld (%s)\n", dbg_frame, bad ? "failed" : "ok"); fflush(dbg); }
    SDL_SetWindowTitle(win, bad ? "Egg Island - no saved state" : "Egg Island - state loaded");
    return !bad;
}

/* returns 0 to quit */
static int do_action(MenuAction a) {
    char p[1024];
    switch (a) {
    case MA_NONE: break;
    case MA_PLAY: if (rom_ok) start_game(0); break;
    case MA_CONTINUE: if (rom_ok) start_game(1); break;
    case MA_CHOOSE_ROM: if (pick_rom(p, sizeof p)) choose_rom(p); break;
    case MA_EXIT: return 0;
    case MA_RESUME: resume_game(); break;
    case MA_SAVE_STATE: save_state(); break;
    case MA_LOAD_STATE: if (load_state()) { audio_stop(); resume_game(); } break;
    case MA_RESET_GAME: start_game(0); break;
    case MA_QUIT_TO_LAUNCHER: audio_stop(); rewind_clear(); session_drop(); unlink_file(); menu_open(0); mode = M_LAUNCHER; refresh_state_info(); break;   /* Exit game */
    case MA_RESUME_SESSION: if (rom_ok && has_session) resume_session(); break;
    case MA_FILE_PLAY: if (rom_ok) start_file(file_sel); break;
    case MA_FILE_UNDO: if (file_sel >= 0 && file_sel < SF_COUNT) sf_undo(file_path[file_sel]); refresh_state_info(); break;
    case MA_FILE_DELETE:
        if (file_sel >= 0 && file_sel < SF_COUNT) {
            sf_delete(file_path[file_sel]);
            if (last_file == file_sel + 1) { last_file = 0; save_config(); }
        }
        refresh_state_info();
        break;
    case MA_SETTINGS: settings_changed(); break;
    case MA_KEYS: save_config(); break;
    case MA_RESET_KEYS: default_bindings(); save_config(); break;
    case MA_RESET_SETTINGS: set = default_settings; settings_changed(); break;
    case MA_SEARCH_UPDATES: update_start(EGG_VERSION); break;
    case MA_INSTALL_UPDATE: update_install(); break;
    case MA_RESTART: if (update_restart()) return 0; break;
    }
    return 1;
}

/* ---- rewind ------------------------------------------------------------------------------------------- */

#define REWIND_SPEED 2          /* snapshots popped per shown frame: rewinds at 2x */
static int rewinding;

#define FAST_SPEED 4            /* frames played per shown frame while fast forward is held */

static int hotkey_held(SDL_GameController *gc, int hk) {   /* rewind and fast forward work while held */
    const Uint8 *ks = SDL_GetKeyboardState(NULL);
    if (hotkeys[hk] != SDLK_UNKNOWN && ks[SDL_GetScancodeFromKey(hotkeys[hk])]) return 1;
    return gc && hotpad[hk] >= 0 && SDL_GameControllerGetButton(gc, (SDL_GameControllerButton)hotpad[hk]);
}

/* one shown frame while rewinding: go back, then run a silent frame with no input to draw the picture
 * (snapshots don't keep it); the next pop throws that frame away again */
static void rewind_frame(void) {
    if (!rewinding) {
        rewinding = 1;
        if (dev) SDL_ClearQueuedAudio(dev);
        SDL_SetWindowTitle(win, "Egg Island - rewinding");
    }
    int ok = 0;
    for (int i = 0; i < REWIND_SPEED; i++) ok |= rewind_pop(&nes);
    if (!ok) { SDL_SetWindowTitle(win, "Egg Island - rewind: nothing older kept"); return; }
    /* draw it: run one silent frame with no input, then put the machine back (nes_restore leaves the picture) */
    static uint8_t *here;
    if (!here && !(here = malloc(nes_snapshot_size()))) return;
    nes_snapshot(&nes, here);
    nes.pad[0] = 0;
    nes_run_frame(&nes);
    nes_restore(&nes, here);
}

/* a hotkey while playing (key or gamepad button); returns 0 to quit */
static int do_hotkey(int hk) {
    switch (hk) {
    case HK_PAUSE:
        if (!use_menu) return 0;
        pause_game();
        break;
    case HK_RESET: nes_reset(&nes); rewind_clear(); unlink_file(); break;
    case HK_SAVE: save_state(); break;
    case HK_LOAD: load_state(); break;
    case HK_FLICKER:
        if (set.widescreen) { SDL_SetWindowTitle(win, "Egg Island - sprite limit is always off in widescreen"); break; }
        set.flicker ^= 1;
        settings_changed();
        SDL_SetWindowTitle(win, set.flicker ? "Egg Island - sprite limit on (original)" : "Egg Island - sprite limit off");
        break;
    case HK_FPS: set.show_fps ^= 1; settings_changed(); break;
    case HK_WIDESCREEN: set.widescreen = set.widescreen ? 0 : set.last_wide; settings_changed(); break;
    case HK_FULLSCREEN: set.fullscreen ^= 1; settings_changed(); break;
    }
    return 1;
}
/* Esc always pauses, whatever the pause key is; rewind and fast forward are held, not pressed */
static int handle_key(SDL_Keycode key) {
    if (key == SDLK_ESCAPE) return do_hotkey(HK_PAUSE);
    for (int i = 0; i < HK_COUNT; i++)
        if (i != HK_REWIND && i != HK_FAST && i != HK_PAUSE && hotkeys[i] != SDLK_UNKNOWN && key == hotkeys[i]) return do_hotkey(i);
    return 1;
}
static int handle_pad(int b) {
    for (int i = 0; i < HK_COUNT; i++)
        if (i != HK_REWIND && i != HK_FAST && hotpad[i] >= 0 && b == hotpad[i]) return do_hotkey(i);
    return 1;
}

static MenuModel model(SDL_GameController *gc) {
    MenuModel m = { mode == M_PAUSE, rom_ok, rom, rom_err[0] ? rom_err : NULL, has_state, state_time,
                    gc != NULL, EGG_VERSION, &set, keymap, has_session, session_time, padmap, hotkeys, hotpad,
                    file_card, run.linked ? run_file : 0, last_file, &file_sel };
    return m;
}

/* after each played frame: autosave after a stage, the island's items back after a game over */
static void file_tick(void) {
    if (!set.save_files || !run.linked) return;
    int r = sf_tick(&run, &nes, set.all_stages || set.skip_eggs);
    if (r == SF_SAVED) osd("File %d saved", run_file);
    else if (r == SF_SAVE_FAILED) osd("Couldn't save file %d", run_file);
    else if (r == SF_RESTORED) osd("Items and lives from the start of the island", 0);
    if (!run.linked) link_changed();                 /* another game was started from the title */
}

int main(int argc, char **argv) {
    const char *cfg_arg = NULL;
    int debug = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc) cfg_arg = argv[++i];
        else if (!strcmp(argv[i], "--debug")) debug = 1;
        else snprintf(rom, sizeof rom, "%s", argv[i]);
    }
    /* draw at the display's real resolution: otherwise Windows stretches the window on scaled displays and the
     * menu text gets blurry */
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_SCALING, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
#ifdef _WIN32
    char *base = SDL_GetBasePath();                  /* settings next to the program */
#else
    char *base = SDL_GetPrefPath("", "EggIsland");   /* ~/.local/share/EggIsland/ (no org folder) */
    if (!base) base = SDL_GetBasePath();
#endif
    snprintf(ini_path, sizeof ini_path, "%segg_island.ini", base ? base : "");
    if (cfg_arg) snprintf(cfg_path, sizeof cfg_path, "%s", cfg_arg);
    else {
        FILE *t = fopen("egg_island.cfg", "r");
        if (t) { fclose(t); snprintf(cfg_path, sizeof cfg_path, "egg_island.cfg"); }
        else snprintf(cfg_path, sizeof cfg_path, "%segg_island.cfg", base ? base : "");
    }
    char base_dir[1024];
    snprintf(base_dir, sizeof base_dir, "%s", base ? base : "");
    SDL_free(base);
    set = default_settings;
    default_bindings();
    load_config();
    if (keys_version < 2 && keymap[BTN_A] == SDLK_k && keymap[BTN_B] == SDLK_l) {   /* the old defaults: L jumps now */
        keymap[BTN_A] = SDLK_l; keymap[BTN_B] = SDLK_k;
    }
#ifdef RECOMP
    cpu_run_until = run_recomp;
#endif

    win = SDL_CreateWindow("Egg Island", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           (256 + 2 * format_margin()) * set.scale, 240 * set.scale,
                           SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI
                           | (set.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    SDL_SetWindowMinimumSize(win, 512, 400);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | (set.vsync ? SDL_RENDERER_PRESENTVSYNC : 0));
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, WS_WIDTH_MAX, 240);
    SDL_SetTextureScaleMode(tex, set.filter == 2 ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
    if (!set.fullscreen) { size_window(); SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED); }

    /* NES options: the sprite limit first, so ws_enable remembers it for when widescreen goes off */
    nes.opt_no_sprite_limit = !set.flicker;
    update_width();
    apply_overclock();
    apply_rewind();
    apply_gameplay_options();
    applied = set;
    set_title();

    if (debug) debug_open(base_dir);
    update_cleanup();
    use_menu = menu_init(ren);
    menu_window_icon(win);
    if (use_menu) {
        if (rom[0] || rom_path_recall(ini_path, rom, sizeof rom)) {
            char p[1024];
            snprintf(p, sizeof p, "%s", rom);
            rom[0] = 0;
            if (!try_rom(p)) snprintf(rom_err, sizeof rom_err, "The ROM used last time is missing or changed");
        }
        menu_open(0);
        mode = M_LAUNCHER;
    } else {
        if (!load_rom_with_dialogs()) return 1;
        start_game(0);
    }

    SDL_AudioSpec want = {0}, have;
    want.freq = SAMPLE_RATE; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 1024;
    dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);

    SDL_GameController *gc = NULL;
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i)) { gc = SDL_GameControllerOpen(i); break; }

    Uint64 freq = SDL_GetPerformanceFrequency(), t0 = SDL_GetPerformanceCounter();
    double next = 0.0;
    int running = 1;
    while (running) {
        MenuModel mm = model(gc);
        SDL_Event e;
        while (running && SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) session_save();
            else if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_F12 && dbg) debug_dump();
            else if (e.type == SDL_CONTROLLERDEVICEADDED && !gc) gc = SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_CONTROLLERDEVICEREMOVED && gc
                     && e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc))) {
                SDL_GameControllerClose(gc); gc = NULL;
            } else if (e.type == SDL_DROPFILE) {
                if (mode == M_LAUNCHER) choose_rom(e.drop.file);
                SDL_free(e.drop.file);
            } else if (mode == M_PLAY) {
                if (e.type == SDL_KEYDOWN && !e.key.repeat) running = handle_key(e.key.keysym.sym);
                else if (e.type == SDL_CONTROLLERBUTTONDOWN && use_menu && gc) {
                    int b = e.cbutton.button;
                    if (b == SDL_CONTROLLER_BUTTON_GUIDE        /* always pause, whatever the bindings */
                        || (b == SDL_CONTROLLER_BUTTON_START && SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK))
                        || (b == SDL_CONTROLLER_BUTTON_BACK && SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START)))
                        pause_game();
                    else running = handle_pad(b);
                }
            } else {
                mm.paused = mode == M_PAUSE;
                running = do_action(menu_event(&mm, &e));
            }
        }
        if (!running) break;

        {   /* auto: the window's shape changed (or the format); in the pause menu the frozen picture follows */
            static int shown_width;
            update_width();
            if (mode == M_PAUSE && shown_width && shown_width != picture_width()) redraw_paused();
            shown_width = picture_width();
        }

        if (mode == M_PLAY) {
            double ft0 = (double)(SDL_GetPerformanceCounter() - t0) / freq;
            if (set.rewind && hotkey_held(gc, HK_REWIND)) rewind_frame();
            else {
                if (rewinding) { rewinding = 0; set_title(); }
                int fast = hotkey_held(gc, HK_FAST);         /* fast forward: several frames, no sound */
                for (int i = 0; i < (fast ? FAST_SPEED : 1); i++) {
                    nes.pad[0] = read_pad(gc);
                    nes_run_frame(&nes);
                    file_tick();
                    if (++session_frames >= SESSION_FRAMES) session_save();
                    if (set.rewind) rewind_push(&nes);
                    if (fast) nes.apu.buf_len = 0; else queue_audio();
                }
            }
            upload_frame();
            double ft1 = (double)(SDL_GetPerformanceCounter() - t0) / freq;
            present_game();
            debug_frame(ft0, ft1, (double)(SDL_GetPerformanceCounter() - t0) / freq, mode);
        } else {
            MenuModel m2 = model(gc);
            SDL_Rect src = { 0, 0, frame_w, 240 }, dst = picture_rect(frame_w);
            MenuAction a = menu_draw(&m2, ren, mode == M_PAUSE ? tex : NULL, &src, &dst);
            SDL_RenderPresent(ren);
            running = do_action(a);
        }

        next += FRAME_TIME;                              /* pace to 60.0988 Hz */
        for (;;) {
            double t = (double)(SDL_GetPerformanceCounter() - t0) / freq;
            if (t >= next) { if (t - next > 0.25) next = t; break; }
            if (next - t > 0.002) SDL_Delay(1);
        }
    }
    session_save();                                  /* closed during a game: resume it next time */
    menu_quit();
    if (gc) SDL_GameControllerClose(gc);
    if (dev) SDL_CloseAudioDevice(dev);
    SDL_Quit();
    return 0;
}

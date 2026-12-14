/* Portable front end (SDL2): window, keyboard + gamepad, remappable keys, audio, save states.
 *
 *   egg_island_sdl [ROM] [--config FILE]     default config: egg_island.cfg
 *
 * Without a ROM argument it uses the one from last time (egg_island.ini next to the program), else asks for it.
 * Default keys: W A S D (or arrows) = D-pad, K = A (jump), L = B (attack), Enter = Start, Right Shift = Select,
 *   F5 save state, F9 load state, F7 toggle the 8-sprite limit, F8 widescreen, F11 fullscreen, F2 reset, Esc quit.
 * Gamepad: D-pad / left stick, A or B face buttons, Start, Back = Select.
 * Config file lines:  up=W  down=S  left=A  right=D  a=K  b=L  start=Return  select=Right Shift
 *   (names as SDL_GetKeyFromName understands them, e.g. "Space", "Left Ctrl", "K").
 * Built with -DRECOMP it runs the recompiled core, otherwise the interpreter (release build). */
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include "nes.h"

#define SCALE         3
#define SAMPLE_RATE   44100
#define FRAME_TIME    (1.0 / 60.0988)         /* NTSC frame rate */
#define STICK_DEAD    16000                   /* left stick threshold for the D-pad */

static NES nes;
static uint32_t wide_buf[WS_WIDTH * 240], ws_line_buf[WS_WIDTH * 240];
static int widescreen, fullscreen;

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
static SDL_Keycode keymap[BTN_COUNT] = { SDLK_k, SDLK_l, SDLK_RSHIFT, SDLK_RETURN, SDLK_w, SDLK_s, SDLK_a, SDLK_d };

static void load_config(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '='), *nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        for (int i = 0; i < BTN_COUNT; i++)
            if (!SDL_strcasecmp(line, btn_names[i])) {
                SDL_Keycode k = SDL_GetKeyFromName(eq + 1);
                if (k != SDLK_UNKNOWN) keymap[i] = k;
                else fprintf(stderr, "config: unknown key name '%s'\n", eq + 1);
            }
    }
    fclose(f);
}

static uint8_t read_gamepad(SDL_GameController *gc) {
    static const struct { SDL_GameControllerButton button; int bit; } map[] = {
        { SDL_CONTROLLER_BUTTON_A, BTN_A }, { SDL_CONTROLLER_BUTTON_B, BTN_A },
        { SDL_CONTROLLER_BUTTON_X, BTN_B }, { SDL_CONTROLLER_BUTTON_Y, BTN_B },
        { SDL_CONTROLLER_BUTTON_START, BTN_START }, { SDL_CONTROLLER_BUTTON_BACK, BTN_SELECT },
        { SDL_CONTROLLER_BUTTON_DPAD_UP, BTN_UP }, { SDL_CONTROLLER_BUTTON_DPAD_DOWN, BTN_DOWN },
        { SDL_CONTROLLER_BUTTON_DPAD_LEFT, BTN_LEFT }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, BTN_RIGHT },
    };
    uint8_t b = 0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (SDL_GameControllerGetButton(gc, map[i].button)) b |= 1 << map[i].bit;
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
        if (ks[SDL_GetScancodeFromKey(keymap[i])]) b |= 1 << i;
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

/* ---- choosing the ROM --------------------------------------------------------------------------------- */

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
#else
static int pick_rom(char *path, int size) { (void)path; (void)size; return 0; }
#endif

static void message(Uint32 flags, const char *text) { SDL_ShowSimpleMessageBox(flags, "Egg Island", text, NULL); }

/* Loads the ROM given (or remembered, or picked) into nes; asks again until it is the right game. */
static int load_rom(char *rom, int size, const char *ini) {
    if (!rom[0]) rom_path_recall(ini, rom, size);
    for (;;) {
        FILE *t = rom[0] ? fopen(rom, "rb") : NULL;
        if (t) fclose(t);
        else if (!pick_rom(rom, size)) {
            message(SDL_MESSAGEBOX_ERROR, "No ROM selected. Drag your Adventure Island II (NES) ROM onto "
                                          "egg_island_sdl, or pass its path as an argument.");
            return 0;
        }
        if (nes_load(&nes, rom)) {
            message(SDL_MESSAGEBOX_ERROR, "Could not load that file as an MMC3 NES ROM.");
            rom[0] = 0; continue;
        }
        if (!nes_is_expected_game(&nes)) {
            message(SDL_MESSAGEBOX_WARNING, "That ROM is not Adventure Island II (NES). "
                                            "Please pick your Adventure Island II ROM.");
            rom[0] = 0; continue;
        }
        rom_path_remember(ini, rom);
        return 1;
    }
}

/* ---- keys --------------------------------------------------------------------------------------------- */

static void toggle_widescreen(SDL_Window *win, SDL_Renderer *ren) {
    widescreen ^= 1;
    ws_enable(&nes, ws_line_buf, widescreen);
    int w = widescreen ? WS_WIDTH : 256;
    SDL_RenderSetLogicalSize(ren, w, 240);
    if (!fullscreen) SDL_SetWindowSize(win, w * SCALE, 240 * SCALE);
    SDL_SetWindowTitle(win, widescreen ? "Egg Island - widescreen (not the original game: enemies spawn further out)"
                                       : "Egg Island - original 4:3");
}

/* returns 0 to quit */
static int handle_key(SDL_Keycode key, SDL_Window *win, SDL_Renderer *ren, const char *state_path) {
    switch (key) {
    case SDLK_ESCAPE: return 0;
    case SDLK_F2: nes_reset(&nes); break;
    case SDLK_F5:
        SDL_SetWindowTitle(win, nes_save_state(&nes, state_path) ? "Egg Island - save failed"
                                                                  : "Egg Island - state saved (F9 loads)");
        break;
    case SDLK_F9:
        SDL_SetWindowTitle(win, nes_load_state(&nes, state_path) ? "Egg Island - no saved state"
                                                                  : "Egg Island - state loaded");
        break;
    case SDLK_F7:
        nes.opt_no_sprite_limit ^= 1;
        SDL_SetWindowTitle(win, nes.opt_no_sprite_limit ? "Egg Island - sprite limit off"
                                                         : "Egg Island - sprite limit on (original)");
        break;
    case SDLK_F8: toggle_widescreen(win, ren); break;
    case SDLK_F11:
        fullscreen ^= 1;
        SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        break;
    }
    return 1;
}

/* ---- output ------------------------------------------------------------------------------------------- */

static void present(SDL_Renderer *ren, SDL_Texture *tex) {
    SDL_Rect src = { 0, 0, 256, 240 };
    if (widescreen) {
        memcpy(wide_buf, ws_line_buf, sizeof wide_buf);  /* margins and margin sprites are drawn during the frame */
        src.w = WS_WIDTH;
        SDL_UpdateTexture(tex, &src, wide_buf, src.w * 4);
    } else SDL_UpdateTexture(tex, &src, nes.framebuffer, 256 * 4);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, &src, NULL);
    SDL_RenderPresent(ren);
}

static void queue_audio(SDL_AudioDeviceID dev, int *started) {
    if (!dev) return;
    if (SDL_GetQueuedAudioSize(dev) < SAMPLE_RATE / 4 * 2)          /* keep < 250 ms queued */
        SDL_QueueAudio(dev, nes.apu.buf, nes.apu.buf_len * 2);
    /* playback starts once ~3 frames are queued: no underrun crackle at start */
    if (!*started && SDL_GetQueuedAudioSize(dev) >= 3 * 735 * 2) { SDL_PauseAudioDevice(dev, 0); *started = 1; }
}

int main(int argc, char **argv) {
    static char rom[1024], ini[1100];
    const char *cfg = "egg_island.cfg";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc) cfg = argv[++i];
        else snprintf(rom, sizeof rom, "%s", argv[i]);
    }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    char *base = SDL_GetBasePath();
    snprintf(ini, sizeof ini, "%segg_island.ini", base ? base : "");
    SDL_free(base);
    if (!load_rom(rom, sizeof rom, ini)) return 1;
    load_config(cfg);
#ifdef RECOMP
    cpu_run_until = run_recomp;
#endif
    nes_reset(&nes);
    char state_path[1100];
    snprintf(state_path, sizeof state_path, "%s.state", rom);

    SDL_Window *win = SDL_CreateWindow("Egg Island", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       256 * SCALE, 240 * SCALE, SDL_WINDOW_RESIZABLE);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    SDL_RenderSetLogicalSize(ren, 256, 240);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, WS_WIDTH, 240);

    SDL_AudioSpec want = {0}, have;
    want.freq = SAMPLE_RATE; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 1024;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    int audio_started = 0;

    SDL_GameController *gc = NULL;
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i)) { gc = SDL_GameControllerOpen(i); break; }

    Uint64 freq = SDL_GetPerformanceFrequency(), t0 = SDL_GetPerformanceCounter();
    double next = 0.0;
    int running = 1;
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            else if (e.type == SDL_CONTROLLERDEVICEADDED && !gc) gc = SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_KEYDOWN && !e.key.repeat && !handle_key(e.key.keysym.sym, win, ren, state_path))
                running = 0;
        }
        nes.pad[0] = read_pad(gc);
        nes_run_frame(&nes);
        queue_audio(dev, &audio_started);
        present(ren, tex);
        next += FRAME_TIME;                              /* pace to 60.0988 Hz */
        for (;;) {
            double t = (double)(SDL_GetPerformanceCounter() - t0) / freq;
            if (t >= next) { if (t - next > 0.25) next = t; break; }
            if (next - t > 0.002) SDL_Delay(1);
        }
    }
    if (gc) SDL_GameControllerClose(gc);
    if (dev) SDL_CloseAudioDevice(dev);
    SDL_Quit();
    return 0;
}

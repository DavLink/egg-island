/* Portable front end (SDL2): window, keyboard + gamepad, remappable keys, audio, save states.
 *
 *   egg_island_sdl [ROM] [--config FILE]        default ROM: adventure2.nes, default config: egg_island.cfg
 *
 * Default keys: W A S D (or arrows) = D-pad, K = A (jump), L = B (attack), Enter = Start, Right Shift = Select,
 *   F5 save state, F9 load state, F7 toggle the 8-sprite limit, F8 widescreen, F11 fullscreen, F2 reset, Esc quit.
 * Gamepad: D-pad / left stick, A or B face buttons, Start, Back = Select.
 * Config file lines:  up=W  down=S  left=A  right=D  a=K  b=L  start=Return  select=Right Shift
 *   (names as SDL_GetKeyFromName understands them, e.g. "Space", "Left Ctrl", "K").
 * Built with -DRECOMP it runs the recompiled core (+ hand-written routines). */
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include "nes.h"

static NES nes;
#define WS_MARGIN 64
static uint32_t wide_buf[(256 + 2 * WS_MARGIN) * 240], ws_line_buf[(256 + 2 * WS_MARGIN) * 240];
static int widescreen;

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
    if (gc) {
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A)) b |= 1 << BTN_A;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B)) b |= 1 << BTN_A;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X)) b |= 1 << BTN_B;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y)) b |= 1 << BTN_B;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START)) b |= 1 << BTN_START;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK)) b |= 1 << BTN_SELECT;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP)) b |= 1 << BTN_UP;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) b |= 1 << BTN_DOWN;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) b |= 1 << BTN_LEFT;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) b |= 1 << BTN_RIGHT;
        int x = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX), y = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
        if (x < -16000) b |= 1 << BTN_LEFT;
        if (x > 16000) b |= 1 << BTN_RIGHT;
        if (y < -16000) b |= 1 << BTN_UP;
        if (y > 16000) b |= 1 << BTN_DOWN;
    }
    if ((b & 0x30) == 0x30) b &= ~0x30;
    if ((b & 0xC0) == 0xC0) b &= ~0xC0;
    return b;
}

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
static int pick_rom(char *path, int size) {
    OPENFILENAMEA o = {0};
    path[0] = 0;
    o.lStructSize = sizeof o; o.lpstrFilter = "NES ROM (*.nes)\0*.nes\0All files\0*.*\0";
    o.lpstrFile = path; o.nMaxFile = (DWORD)size; o.lpstrTitle = "Egg Island - select your Adventure Island II (NES) ROM";
    o.Flags = OFN_FILEMUSTEXIST;
    return GetOpenFileNameA(&o);
}
#else
static int pick_rom(char *path, int size) { (void)path; (void)size; return 0; }
#endif

int main(int argc, char **argv) {
    /* the ROM: command line, else the one used last time (egg_island.ini next to the program), else ask */
    static char rom[1024], ini[1100];
    const char *cfg = "egg_island.cfg";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc) cfg = argv[++i];
        else snprintf(rom, sizeof rom, "%s", argv[i]);
    }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1;
    }
    { char *base = SDL_GetBasePath(); snprintf(ini, sizeof ini, "%segg_island.ini", base ? base : ""); SDL_free(base); }
    if (!rom[0]) rom_path_recall(ini, rom, sizeof rom);
    for (;;) {
        FILE *t = rom[0] ? fopen(rom, "rb") : NULL;
        if (t) fclose(t);
        else if (!pick_rom(rom, sizeof rom)) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Egg Island",
                "No ROM selected. Drag your Adventure Island II (NES) ROM onto egg_island_sdl, or pass its path as an argument.", NULL);
            return 1;
        }
        if (nes_load(&nes, rom)) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Egg Island", "Could not load that file as an MMC3 NES ROM.", NULL);
            rom[0] = 0; continue;
        }
        if (!nes_is_expected_game(&nes)) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Egg Island",
                "That ROM is not Adventure Island II (NES). Please pick your Adventure Island II ROM.", NULL);
            rom[0] = 0; continue;
        }
        break;
    }
    rom_path_remember(ini, rom);
    load_config(cfg);
#ifdef RECOMP
    cpu_run_until = run_recomp;
#endif
    nes_reset(&nes);
    char state_path[1024]; snprintf(state_path, sizeof state_path, "%s.state", rom);

    SDL_Window *win = SDL_CreateWindow("Egg Island", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       256 * 3, 240 * 3, SDL_WINDOW_RESIZABLE);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    SDL_RenderSetLogicalSize(ren, 256, 240);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 256 + 2 * WS_MARGIN, 240);

    SDL_AudioSpec want = {0}, have;
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 1024;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    int audio_started = 0;           /* playback starts once ~3 frames are queued: no underrun crackle at start */

    SDL_GameController *gc = NULL;
    for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_IsGameController(i)) { gc = SDL_GameControllerOpen(i); break; }

    const double frame_time = 1.0 / 60.0988;
    Uint64 freq = SDL_GetPerformanceFrequency(), t0 = SDL_GetPerformanceCounter();
    double next = 0.0;
    int running = 1, fullscreen = 0;
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            else if (e.type == SDL_CONTROLLERDEVICEADDED && !gc) gc = SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                switch (e.key.keysym.sym) {
                case SDLK_ESCAPE: running = 0; break;
                case SDLK_F2: nes_reset(&nes); break;
                case SDLK_F5: SDL_SetWindowTitle(win, nes_save_state(&nes, state_path) ? "Egg Island - save failed" : "Egg Island - state saved (F9 loads)"); break;
                case SDLK_F9: SDL_SetWindowTitle(win, nes_load_state(&nes, state_path) ? "Egg Island - no saved state" : "Egg Island - state loaded"); break;
                case SDLK_F7: nes.opt_no_sprite_limit ^= 1;
                    SDL_SetWindowTitle(win, nes.opt_no_sprite_limit ? "Egg Island - sprite limit off" : "Egg Island - sprite limit on (original)"); break;
                case SDLK_F8:
                    widescreen ^= 1;
                    ws_spawn_extra = widescreen ? WS_MARGIN : 0;   /* objects spawn as far out as the margin reaches */
                    nes_overclock_lines = widescreen ? 40 : 0;     /* more objects alive: extra CPU time, no slowdown */
                    nes.ws_margin = widescreen ? WS_MARGIN : 0; nes.ws_fb = widescreen ? ws_line_buf : NULL;
                    /* no 8-sprites-per-line flicker in widescreen: it would cut objects at the margin seams */
                    { static int saved_limit; if (widescreen) { saved_limit = nes.opt_no_sprite_limit; nes.opt_no_sprite_limit = 1; }
                      else nes.opt_no_sprite_limit = saved_limit; }
                    SDL_RenderSetLogicalSize(ren, widescreen ? 256 + 2 * WS_MARGIN : 256, 240);
                    if (!fullscreen) SDL_SetWindowSize(win, (widescreen ? 256 + 2 * WS_MARGIN : 256) * 3, 240 * 3);
                    SDL_SetWindowTitle(win, widescreen ? "Egg Island - widescreen (not the original game: enemies spawn further out)" : "Egg Island - original 4:3");
                    break;
                case SDLK_F11: fullscreen ^= 1; SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); break;
                }
            }
        }
        nes.pad[0] = read_pad(gc);
        nes_run_frame(&nes);
        if (dev && SDL_GetQueuedAudioSize(dev) < 44100 / 4 * 2)   /* keep < 250 ms queued */
            SDL_QueueAudio(dev, nes.apu.buf, nes.apu.buf_len * 2);
        if (dev && !audio_started && SDL_GetQueuedAudioSize(dev) >= 3 * 735 * 2) { SDL_PauseAudioDevice(dev, 0); audio_started = 1; }
        SDL_Rect src = { 0, 0, 256, 240 };
        if (widescreen) {
            memcpy(wide_buf, ws_line_buf, sizeof wide_buf);   /* margins and margin sprites are drawn during the frame */
            src.w = 256 + 2 * WS_MARGIN;
            SDL_UpdateTexture(tex, &src, wide_buf, src.w * 4);
        } else SDL_UpdateTexture(tex, &src, nes.framebuffer, 256 * 4);
        SDL_RenderClear(ren); SDL_RenderCopy(ren, tex, &src, NULL); SDL_RenderPresent(ren);
        next += frame_time;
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

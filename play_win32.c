/* Windows front end: window (GDI), keyboard, audio (waveOut), 60.0988 Hz pacing.
 *
 *   egg_island.exe [ROM]      (asks for the ROM with a file dialog when none is given / found)
 *
 * Keys: W A S D (or arrows) = D-pad, K = A (jump), L = B (attack), Enter = Start, Right Shift / Backspace = Select,
 *       F2 = reset, F5 = save state, F9 = load state, F7 = toggle 8-sprite limit, F8 = widescreen, Esc = quit.
 * Built with -DRECOMP it runs the recompiled core, otherwise the interpreter. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <commdlg.h>
#include <stdio.h>
#include <string.h>
#include "nes.h"

#define SCALE 3
#define NBUF 8
#define BUFSAMPLES 2048

static NES nes;
#define WS_MARGIN 64
static uint32_t wide_buf[(256 + 2 * WS_MARGIN) * 240], ws_line_buf[(256 + 2 * WS_MARGIN) * 240];
static int widescreen;
static int running = 1;
static BITMAPINFO bmi;
static HWAVEOUT wo;
static WAVEHDR hdr[NBUF];
static int16_t audio[NBUF][BUFSAMPLES];
static int next_buf;
static char state_path[MAX_PATH + 8];
static HWND main_wnd;
static void set_title(const char *msg) {
    char t[256];
    snprintf(t, sizeof t, "Egg Island%s%s", msg ? "  -  " : "", msg ? msg : "");
    SetWindowTextA(main_wnd, t);
}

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

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CLOSE: running = 0; return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) running = 0;
        if (w == VK_F2) nes_reset(&nes);
        if (w == VK_F5) set_title(nes_save_state(&nes, state_path) ? "save failed" : "state saved (F9 loads)");
        if (w == VK_F9) set_title(nes_load_state(&nes, state_path) ? "no saved state" : "state loaded");
        if (w == VK_F8) {
            widescreen ^= 1; ws_spawn_extra = widescreen ? WS_MARGIN : 0;   /* objects spawn as far out as the margin reaches */
            nes_overclock_lines = widescreen ? 40 : 0;     /* more objects alive: extra CPU time, no slowdown */
            nes.ws_margin = widescreen ? WS_MARGIN : 0; nes.ws_fb = widescreen ? ws_line_buf : NULL;
            /* no 8-sprites-per-line flicker in widescreen: it would cut objects at the margin seams */
            { static int saved_limit; if (widescreen) { saved_limit = nes.opt_no_sprite_limit; nes.opt_no_sprite_limit = 1; }
              else nes.opt_no_sprite_limit = saved_limit; }
            bmi.bmiHeader.biWidth = widescreen ? 256 + 2 * WS_MARGIN : 256;
            RECT r = {0, 0, bmi.bmiHeader.biWidth * SCALE, 240 * SCALE};
            AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
            SetWindowPos(h, 0, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
            set_title(widescreen ? "widescreen (not the original game: enemies spawn further out)" : "original 4:3");
        }
        if (w == VK_F7) { nes.opt_no_sprite_limit ^= 1; set_title(nes.opt_no_sprite_limit ? "sprite limit off" : "sprite limit on (original)"); }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT r; GetClientRect(h, &r);
        if (widescreen) memcpy(wide_buf, ws_line_buf, sizeof wide_buf);   /* margins + margin sprites drawn during the frame */
        StretchDIBits(dc, 0, 0, r.right, r.bottom, 0, 0, bmi.bmiHeader.biWidth, 240,
                      widescreen ? (void *)wide_buf : (void *)nes.framebuffer, &bmi, DIB_RGB_COLORS, SRCCOPY);
        EndPaint(h, &ps); return 0;
    }
    }
    return DefWindowProc(h, m, w, l);
}

static uint8_t read_pad(HWND h) {
    if (GetForegroundWindow() != h) return 0;
    uint8_t b = 0;
    if (GetAsyncKeyState('K') & 0x8000) b |= 0x01;
    if (GetAsyncKeyState('L') & 0x8000) b |= 0x02;
    if ((GetAsyncKeyState(VK_RSHIFT) | GetAsyncKeyState(VK_BACK)) & 0x8000) b |= 0x04;
    if (GetAsyncKeyState(VK_RETURN) & 0x8000) b |= 0x08;
    if ((GetAsyncKeyState('W') | GetAsyncKeyState(VK_UP)) & 0x8000) b |= 0x10;
    if ((GetAsyncKeyState('S') | GetAsyncKeyState(VK_DOWN)) & 0x8000) b |= 0x20;
    if ((GetAsyncKeyState('A') | GetAsyncKeyState(VK_LEFT)) & 0x8000) b |= 0x40;
    if ((GetAsyncKeyState('D') | GetAsyncKeyState(VK_RIGHT)) & 0x8000) b |= 0x80;
    if ((b & 0x30) == 0x30) b &= ~0x30;        /* no impossible U+D / L+R */
    if ((b & 0xC0) == 0xC0) b &= ~0xC0;
    return b;
}

static void audio_open(void) {
    WAVEFORMATEX f = {0};
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 1; f.nSamplesPerSec = 44100;
    f.wBitsPerSample = 16; f.nBlockAlign = 2; f.nAvgBytesPerSec = 88200;
    if (waveOutOpen(&wo, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { wo = 0; return; }
    for (int i = 0; i < NBUF; i++) { hdr[i].dwFlags = WHDR_DONE; }
    waveOutPause(wo);                /* playback starts once a few frames are queued: no underrun crackle */
}
static int audio_queued;
static void audio_push(const int16_t *s, int count) {
    if (!wo || count <= 0) return;
    WAVEHDR *h = &hdr[next_buf];
    if (!(h->dwFlags & WHDR_DONE)) return;      /* all buffers queued: drop this frame's audio */
    if (h->dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, h, sizeof *h);
    if (count > BUFSAMPLES) count = BUFSAMPLES;
    memcpy(audio[next_buf], s, count * 2);
    memset(h, 0, sizeof *h);
    h->lpData = (LPSTR)audio[next_buf]; h->dwBufferLength = count * 2;
    waveOutPrepareHeader(wo, h, sizeof *h);
    waveOutWrite(wo, h, sizeof *h);
    next_buf = (next_buf + 1) % NBUF;
    if (++audio_queued == 3) waveOutRestart(wo);
}

static int pick_rom(char *path, int size) {
    OPENFILENAMEA o = {0};
    path[0] = 0;
    o.lStructSize = sizeof o; o.lpstrFilter = "NES ROM (*.nes)\0*.nes\0All files\0*.*\0";
    o.lpstrFile = path; o.nMaxFile = size; o.lpstrTitle = "Egg Island - select your Adventure Island II (NES) ROM";
    o.Flags = OFN_FILEMUSTEXIST;
    return GetOpenFileNameA(&o);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev; (void)show;
    /* the ROM: command line, else the one used last time (egg_island.ini next to the exe), else ask */
    char rom[MAX_PATH] = "", ini[MAX_PATH + 32];
    GetModuleFileNameA(0, ini, MAX_PATH);
    { char *sl = strrchr(ini, '\\'); strcpy(sl ? sl + 1 : ini, "egg_island.ini"); }
    if (cmd && *cmd) { lstrcpynA(rom, cmd[0] == '"' ? cmd + 1 : cmd, MAX_PATH); char *q = strchr(rom, '"'); if (q) *q = 0; }
    else rom_path_recall(ini, rom, MAX_PATH);
    for (;;) {
        if (!rom[0] || GetFileAttributesA(rom) == INVALID_FILE_ATTRIBUTES) { if (!pick_rom(rom, MAX_PATH)) return 1; }
        if (nes_load(&nes, rom)) { MessageBoxA(0, "Could not load that file as an MMC3 NES ROM.", "Egg Island", MB_ICONERROR); rom[0] = 0; continue; }
        if (!nes_is_expected_game(&nes)) {
            MessageBoxA(0, "That ROM is not Adventure Island II (NES). Please pick your Adventure Island II ROM.", "Egg Island", MB_ICONWARNING);
            rom[0] = 0; continue;
        }
        break;
    }
    rom_path_remember(ini, rom);
#ifdef RECOMP
    cpu_run_until = run_recomp;
#endif
    nes_reset(&nes);
    snprintf(state_path, sizeof state_path, "%s.state", rom);

    WNDCLASSA wc = {0};
    wc.lpfnWndProc = wndproc; wc.hInstance = inst; wc.lpszClassName = "EggIsland";
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    RegisterClassA(&wc);
    RECT r = {0, 0, 256 * SCALE, 240 * SCALE};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hw = CreateWindowA("EggIsland", "Egg Island", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, 0, 0, inst, 0);
    main_wnd = hw;
    bmi.bmiHeader.biSize = sizeof bmi.bmiHeader; bmi.bmiHeader.biWidth = 256; bmi.bmiHeader.biHeight = -240;
    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
    audio_open();
    timeBeginPeriod(1);

    LARGE_INTEGER freq, t0, now;
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
    const double frame_time = 1.0 / 60.0988;
    double next = 0.0;
    while (running) {
        MSG msg;
        while (PeekMessage(&msg, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        nes.pad[0] = read_pad(hw);
        nes_run_frame(&nes);
        audio_push(nes.apu.buf, nes.apu.buf_len);
        InvalidateRect(hw, 0, FALSE); UpdateWindow(hw);
        next += frame_time;
        for (;;) {
            QueryPerformanceCounter(&now);
            double t = (double)(now.QuadPart - t0.QuadPart) / freq.QuadPart;
            if (t >= next) { if (t - next > 0.25) next = t; break; }
            if (next - t > 0.002) Sleep(1);
        }
    }
    timeEndPeriod(1);
    if (wo) { waveOutReset(wo); waveOutClose(wo); }
    return 0;
}

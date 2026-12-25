/* Headless runner: boots the user's ROM without a window, feeds scripted input, and writes screenshots, RAM
 * hashes and debugging output. Built twice: headless.exe (interpreter, the reference) and headless_recomp.exe
 * (recompiled core); build.py --verify and coverage.py compare the two.
 *
 * usage: headless ROM FRAMES [options]
 *   -i FILE        inputs: lines "<frame> <buttons>", buttons from A B s(select) S(start) U D L R, or "-";
 *                  the pad keeps that state until the next line
 *   -s LIST        screenshots: "1200,1300" or a range "1100-1500" (outdir/frame_NNNNN.ppm)
 *   -o DIR         output directory for screenshots (default .)
 *   -h             print a RAM hash for every frame          -n   print a hash at every idle checkpoint
 *   -p F0-F1:A=V   write RAM address A (hex) = V before each frame in [F0, F1] (up to 64)
 *   -S F PATH      save a state after frame F                 -L F PATH   load a state before frame F
 *   -w PATH        write the audio to a WAV file
 *   -W M           widescreen with M-pixel margins (wide screenshots + self-check)
 *   -X PX          widescreen spawn distance                  -O LINES    overclock (extra CPU lines/frame)
 *   -F PATH        play into a save file (savefile.c): continue it if it exists, else a new game; autosaves and the
 *                  game-over item restore are reported on stderr
 *   -G LIST        gameplay options: any of energy,lives,items,start9 (infinite energy, start with max lives, items and lives
 *                  up to 99, start with 9 of each item); experimental: allstages (visit every stage), skipeggs + egg=1..8|r (skip the egg room)
 * Debugging variables: OBJ_LOG, RAM_WATCH=B2,610, OAM_DUMP=frame|list|from-to, WS_OLD, WS_COLSTATS, NMI_TRACE_ALL,
 * NMI_DUMP/NMI_DUMP_FILE, TRACE_ROUTINE=addr, FALLBACK_LOG=path (recompiled core). */
#include "nes.h"
#include "game_ram.h"
#include "savefile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_POKES  64
#define MAX_INPUTS 4096
#define MAX_MARGIN 128

/* ---- recompiled core ---------------------------------------------------------------------------------- */
#ifdef RECOMP
void recomp_exec(NES *n, uint64_t until);
extern unsigned long long recomp_fallback_steps;
extern unsigned long long oracle_calls, oracle_skipped;
static uint32_t fallback_count[16][0x8000];      /* PRG bank x (addr - $8000) */
static uint32_t fallback_ram;
void recomp_on_fallback(NES *n) {
    if (n->pc >= 0x8000) fallback_count[prg_bank_of(n, n->pc)][n->pc - 0x8000]++;
    else fallback_ram++;
}
static void cpu_run_until_recomp(NES *n, uint64_t until) {
    while (n->cycles < until) {
        if (n->nmi_pending) { n->nmi_pending = 0; cpu_nmi(n); continue; }
        if (n->irq_pending && !(n->p & 0x04)) { cpu_irq(n); continue; }
        recomp_exec(n, until);
    }
}
#endif

/* ---- idle checkpoints (-n) ---------------------------------------------------------------------------- */
static long cur_frame;
static long nmi_count;
static void trace_nmi(NES *n) {
    if (getenv("NMI_TRACE_ALL"))
        printf("all %ld cyc=%llu pc=%04X s=%02X $64=%02X $26=%02X\n", cur_frame, (unsigned long long)n->cycles,
               n->pc, n->s, n->ram[0x64], n->ram[0x26]);
    if (n->pc >= 0xE0B5 && n->pc <= 0xE0CD) {        /* frame work finished: main loop idle */
        /* NMI_DUMP=<checkpoint index> NMI_DUMP_FILE=<path>: save RAM at that idle checkpoint */
        if (getenv("NMI_DUMP") && atol(getenv("NMI_DUMP")) == nmi_count) {
            FILE *f = fopen(getenv("NMI_DUMP_FILE"), "wb");
            fwrite(n->ram, 1, 0x800, f);
            fclose(f);
        }
        nmi_count++;
        printf("nmi %08X s=%02X st=%02X/%02X\n", nes_live_ram_hash(n), n->s, n->ram[RAM_STATE], n->ram[RAM_SUBSTATE]);
    }
}

/* ---- options ------------------------------------------------------------------------------------------ */
typedef struct {
    long frames;
    const char *inputs, *shots, *outdir, *wav;
    int hashes, wide;
    long save_frame, load_frame;
    const char *save_path, *load_path, *file_path;
    int npoke;
    long poke_from[MAX_POKES], poke_to[MAX_POKES];
    uint16_t poke_addr[MAX_POKES];
    uint8_t poke_val[MAX_POKES];
} Options;

static void parse_args(Options *o, int argc, char **argv) {
    memset(o, 0, sizeof *o);
    o->frames = atol(argv[2]);
    o->shots = ""; o->outdir = ".";
    o->save_frame = o->load_frame = -1;
    for (int i = 3; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "-i") && more) o->inputs = argv[++i];
        else if (!strcmp(a, "-s") && more) o->shots = argv[++i];
        else if (!strcmp(a, "-o") && more) o->outdir = argv[++i];
        else if (!strcmp(a, "-h")) o->hashes = 1;
        else if (!strcmp(a, "-W") && more) o->wide = atoi(argv[++i]);
        else if (!strcmp(a, "-V") && more) ws_set_fix_vscroll(atoi(argv[++i]));
        else if (!strcmp(a, "-X") && more) ws_spawn_extra = atoi(argv[++i]);
        else if (!strcmp(a, "-O") && more) nes_overclock_lines = atoi(argv[++i]);
        else if (!strcmp(a, "-G") && more) {             /* gameplay options: energy,lives,items */
            const char *g = argv[++i];
            opt_inf_energy = strstr(g, "energy") != NULL;
            opt_inf_lives = strstr(g, "lives") != NULL;
            opt_big_inventory = strstr(g, "items") != NULL;
            opt_start_items = strstr(g, "start9") != NULL;
            opt_all_stages = strstr(g, "allstages") != NULL;
            opt_skip_eggs = strstr(g, "skipeggs") != NULL;
            const char *e = strstr(g, "egg=");                     /* egg=1..8 or egg=r */
            if (e) opt_egg_choice = e[4] >= '1' && e[4] <= '8' ? e[4] - '1' : 8;
        }
        else if (!strcmp(a, "-n")) nmi_trace = trace_nmi;
        else if (!strcmp(a, "-S") && i + 2 < argc) { o->save_frame = atol(argv[++i]); o->save_path = argv[++i]; }
        else if (!strcmp(a, "-L") && i + 2 < argc) { o->load_frame = atol(argv[++i]); o->load_path = argv[++i]; }
        else if (!strcmp(a, "-w") && more) o->wav = argv[++i];
        else if (!strcmp(a, "-F") && more) o->file_path = argv[++i];
        else if (!strcmp(a, "-p") && more && o->npoke < MAX_POKES) {
            long f0, f1; unsigned ad, vv;
            if (sscanf(argv[++i], "%ld-%ld:%x=%x", &f0, &f1, &ad, &vv) == 4) {
                int k = o->npoke++;
                o->poke_from[k] = f0; o->poke_to[k] = f1; o->poke_addr[k] = (uint16_t)ad; o->poke_val[k] = (uint8_t)vv;
            }
        }
    }
}

/* ---- scripted input ----------------------------------------------------------------------------------- */
static uint8_t parse_buttons(const char *s) {
    uint8_t b = 0;
    for (; *s; s++) switch (*s) {
        case 'A': b |= 0x01; break; case 'B': b |= 0x02; break;
        case 's': b |= 0x04; break; case 'S': b |= 0x08; break;
        case 'U': b |= 0x10; break; case 'D': b |= 0x20; break;
        case 'L': b |= 0x40; break; case 'R': b |= 0x80; break;
    }
    return b;
}

static long in_frame[MAX_INPUTS]; static uint8_t in_pad[MAX_INPUTS]; static int nin;
static int load_inputs(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { perror(path); return -1; }
    char btn[64];
    while (nin < MAX_INPUTS && fscanf(f, "%ld %63s", &in_frame[nin], btn) == 2) in_pad[nin++] = parse_buttons(btn);
    fclose(f);
    return 0;
}

/* ---- per-frame debugging output ----------------------------------------------------------------------- */
static void log_objects(NES *n, long fr) {           /* OBJ_LOG: every object slot when it appears/disappears */
    static uint8_t was[16];
    for (int s = 4; s < 16; s++) {
        int act = n->ram[OBJ_FLAGS + s] & 1;
        if (act && !was[s])
            fprintf(stderr, "spawn type=%02X x=%d frame=%ld slot=%d\n", n->ram[OBJ_TYPE + s], obj_x(n->ram, s), fr, s);
        if (!act && was[s]) fprintf(stderr, "gone slot=%d frame=%ld x=%d\n", s, fr, obj_x(n->ram, s));
        was[s] = (uint8_t)act;
    }
}

static void watch_ram(NES *n, long fr) {             /* RAM_WATCH=B2,B3,610: those bytes after every frame */
    char wl[256]; snprintf(wl, sizeof wl, "%s", getenv("RAM_WATCH"));
    fprintf(stderr, "ram %ld", fr);
    for (char *tok = strtok(wl, ","); tok; tok = strtok(NULL, ","))
        fprintf(stderr, " %s=%02X", tok, n->ram[strtol(tok, NULL, 16) & 0x7FF]);
    fputc('\n', stderr);
}

static void dump_oam(NES *n) {                       /* OAM_DUMP=frame: sprites and recorded margin objects */
    for (int i = 0; i < 64; i++) {
        const uint8_t *o = &n->oam[i * 4];
        if (o[0] < 0xF0) fprintf(stderr, "oam %2d y=%3d t=%02X a=%02X x=%3d\n", i, o[0], o[1], o[2], o[3]);
    }
    for (int s = 1; s < 16; s++) {
        const struct WsObj *w = &n->ws_obj_shown[s];
        if (w->drawn) fprintf(stderr, "obj %2d x=%d y=%d frame=%02X flags=%02X\n", s, w->x, w->y, w->frame, w->flags);
    }
}

static int wants_screenshot(const char *shots, long fr) {
    long lo, hi;                                     /* "-s FROM-TO": every frame in a range */
    if (sscanf(shots, "%ld-%ld", &lo, &hi) == 2 && fr >= lo && fr <= hi) return 1;
    char key[32], list[1024];
    snprintf(key, sizeof key, ",%ld,", fr);
    snprintf(list, sizeof list, ",%s,", shots);
    return strstr(list, key) != NULL;
}

static void write_ppm(const char *path, const uint32_t *px, int w, int h) {
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        uint8_t rgb[3] = { (uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i] };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void save_screenshots(NES *n, const Options *o, long fr) {
    char path[512];
    snprintf(path, sizeof path, "%s/frame_%05ld.ppm", o->outdir, fr);
    ppu_write_ppm(n, path);
    if (!o->wide) return;
    static uint32_t wbuf[(256 + 2 * MAX_MARGIN) * 240];
    int w = 256 + 2 * o->wide;
    if (getenv("WS_OLD")) { ws_render(n, wbuf, o->wide); ws_render_objects(n, wbuf, o->wide); }   /* old method */
    else memcpy(wbuf, n->ws_fb, sizeof(uint32_t) * w * 240);         /* drawn line by line during the frame */
    snprintf(path, sizeof path, "%s/frame_%05ld_wide.ppm", o->outdir, fr);
    write_ppm(path, wbuf, w, 240);
    fprintf(stderr, "frame %ld widescreen self-check: %d/1000 playfield pixels match the PPU\n", fr, ws_selftest(n));
}

/* ---- WAV output (44.1 kHz mono 16-bit) ---------------------------------------------------------------- */
static FILE *wav_begin(const char *path) {
    FILE *f = fopen(path, "wb");
    uint8_t hdr[44] = {0};
    fwrite(hdr, 1, 44, f);                           /* placeholder, filled in by wav_end */
    return f;
}
static void wav_end(FILE *f, uint32_t samples) {
    uint32_t data = samples * 2, riff = data + 36, sr = 44100, br = 88200, fmt = 16;
    uint16_t pcm = 1, ch = 1, ba = 2, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f);
    fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    fclose(f);
}

static void print_summary(NES *n, const Options *o) {
    if (getenv("WS_COLSTATS")) {
        extern long long ws_col_bad[256], ws_col_n[256];
        for (int x = 0; x < 256; x++)
            if (ws_col_n[x]) fprintf(stderr, "col %3d miss %5.1f%%\n", x, 100.0 * ws_col_bad[x] / ws_col_n[x]);
    }
    fprintf(stderr, "ran %ld frames, %llu cycles, state $70=%02X $71=%02X area $D2=%02X\n", o->frames,
            (unsigned long long)n->cycles, n->ram[RAM_STATE], n->ram[RAM_SUBSTATE], n->ram[RAM_AREA]);
#ifdef RECOMP
    fprintf(stderr, "recompiled core: %llu instructions fell back to the interpreter (%u from RAM)\n",
            recomp_fallback_steps, fallback_ram);
    fprintf(stderr, "oracle-checked hand-written calls: %llu run, %llu left to the original (could be interrupted)\n",
            oracle_calls, oracle_skipped);
    if (getenv("FALLBACK_LOG")) {
        FILE *f = fopen(getenv("FALLBACK_LOG"), "w");
        for (int b = 0; b < 16; b++)
            for (int a = 0; a < 0x8000; a++)
                if (fallback_count[b][a]) fprintf(f, "%X %04X %u\n", b, a + 0x8000, fallback_count[b][a]);
        fclose(f);
    }
#endif
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: headless ROM FRAMES [-i inputs] [-s f1,f2] [-o dir] [-h]\n"); return 1; }
    static NES nes;
    NES *n = &nes;
    if (nes_load(n, argv[1])) return 1;
    static Options opt;
    parse_args(&opt, argc, argv);
    if (opt.inputs && load_inputs(opt.inputs)) return 1;
    if (getenv("NO_FLICKER") && atoi(getenv("NO_FLICKER"))) n->opt_no_sprite_limit = 1;   /* as the game ships */
#ifdef RECOMP
    cpu_run_until = cpu_run_until_recomp;
#endif
    if (getenv("TRACE_ROUTINE")) {
        extern uint16_t trace_routine_pc;
        trace_routine_pc = (uint16_t)strtol(getenv("TRACE_ROUTINE"), NULL, 16);
    }
    static uint32_t ws_buffer[(256 + 2 * MAX_MARGIN) * 240];
    if (opt.wide) { n->ws_margin = opt.wide; n->ws_fb = ws_buffer; ws_check = 1; }
    nes_reset(n);
    static SaveRun run;
    if (opt.file_path) {
        if (sf_link_continue(&run, opt.file_path, n)) sf_link_new(&run, opt.file_path);
        else fprintf(stderr, "file: continued %s (island %d, cleared %d)\n", opt.file_path, run.h.island, run.h.cleared);
    }
    FILE *wav = opt.wav ? wav_begin(opt.wav) : NULL;
    uint32_t wav_samples = 0;
    int next_input = 0;
    for (long fr = 0; fr < opt.frames; fr++) {
        cur_frame = fr;
        if (fr == opt.load_frame && nes_load_state(n, opt.load_path)) {
            fprintf(stderr, "cannot load %s\n", opt.load_path);
            return 1;
        }
        while (next_input < nin && in_frame[next_input] <= fr) n->pad[0] = in_pad[next_input++];
        for (int q = 0; q < opt.npoke; q++)
            if (fr >= opt.poke_from[q] && fr <= opt.poke_to[q]) nes_write(n, opt.poke_addr[q], opt.poke_val[q]);

        nes_run_frame(n);

        if (opt.file_path) {
            int e = opt_all_stages || opt_skip_eggs, r = sf_tick(&run, n, e);
            if (r == SF_SAVED) fprintf(stderr, "file: saved at frame %ld (island %d, cleared %d, lives %d)\n", fr,
                                       run.h.island, run.h.cleared, run.h.lives);
            else if (r == SF_SAVE_FAILED) fprintf(stderr, "file: save FAILED at frame %ld\n", fr);
            else if (r == SF_RESTORED) fprintf(stderr, "file: game over, restored at frame %ld (lives %d)\n", fr, n->ram[0x7D2]);
            if (!run.linked) { fprintf(stderr, "file: unlinked at frame %ld\n", fr); opt.file_path = NULL; }
        }
        if (getenv("OBJ_LOG")) log_objects(n, fr);
        if (fr == opt.save_frame) nes_save_state(n, opt.save_path);
        if (wav) { fwrite(n->apu.buf, 2, n->apu.buf_len, wav); wav_samples += n->apu.buf_len; }
        if (opt.hashes)
            printf("%ld %08X pc=%04X st=%02X/%02X area=%02X\n", fr, nes_ram_hash(n), n->pc,
                   n->ram[RAM_STATE], n->ram[RAM_SUBSTATE], n->ram[RAM_AREA]);
        if (getenv("RAM_WATCH")) watch_ram(n, fr);
        if (getenv("OAM_DUMP") && wants_screenshot(getenv("OAM_DUMP"), fr)) {   /* a frame, list or range */
            fprintf(stderr, "frame %ld\n", fr);
            dump_oam(n);
        }
        if (wants_screenshot(opt.shots, fr)) save_screenshots(n, &opt, fr);
    }
    if (wav) wav_end(wav, wav_samples);
    print_summary(n, &opt);
    return 0;
}

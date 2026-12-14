/* Headless runner: boots the user's ROM, feeds scripted input, writes screenshots and RAM hashes.
 *
 * usage: headless ROM FRAMES [-i inputs.txt] [-s f1,f2,...] [-o outdir] [-h]
 *   inputs.txt lines: "<frame> <buttons>", buttons from  A B s(select) S(start) U D L R  or "-" for none;
 *                     the pad keeps that state until the next line.
 *   -s  frames to save as outdir/frame_NNNNN.ppm      -h  print a RAM hash for every frame
 */
#include "nes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef RECOMP
void recomp_exec(NES *n, uint64_t until);
extern unsigned long long recomp_fallback_steps;
extern unsigned long long oracle_calls, oracle_skipped;
static uint32_t fallback_count[16][0x8000];      /* PRG bank x (addr - $8000) */
static uint32_t fallback_ram;
void recomp_on_fallback(NES *n) {
    if (n->pc >= 0x8000) fallback_count[prg_bank_of(n, n->pc)][n->pc - 0x8000]++; else fallback_ram++;
}
static void cpu_run_until_recomp(NES *n, uint64_t until) {
    while (n->cycles < until) {
        if (n->nmi_pending) { n->nmi_pending = 0; cpu_nmi(n); continue; }
        if (n->irq_pending && !(n->p & 0x04)) { cpu_irq(n); continue; }
        recomp_exec(n, until);
    }
}
#endif

static long cur_frame;
static long nmi_count;
static void trace_nmi(NES *n) {
    (void)cur_frame;
    if (getenv("NMI_TRACE_ALL"))
        printf("all %ld cyc=%llu pc=%04X s=%02X $64=%02X $26=%02X\n", cur_frame, (unsigned long long)n->cycles, n->pc, n->s, n->ram[0x64], n->ram[0x26]);
    if (n->pc >= 0xE0B5 && n->pc <= 0xE0CD) {        /* frame work finished: main loop idle */
        /* NMI_DUMP=<checkpoint index> NMI_DUMP_FILE=<path>: save RAM at that idle checkpoint */
        if (getenv("NMI_DUMP") && atol(getenv("NMI_DUMP")) == nmi_count) {
            FILE *f = fopen(getenv("NMI_DUMP_FILE"), "wb"); fwrite(n->ram, 1, 0x800, f); fclose(f);
        }
        nmi_count++;
        printf("nmi %08X s=%02X st=%02X/%02X\n", nes_live_ram_hash(n), n->s, n->ram[0x70], n->ram[0x71]);
    }
}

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

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: headless ROM FRAMES [-i inputs] [-s f1,f2] [-o dir] [-h]\n"); return 1; }
    static NES nes;
    NES *n = &nes;
    if (nes_load(n, argv[1])) return 1;
    long frames = atol(argv[2]);
    const char *inputs = NULL, *shots = "", *outdir = ".", *wav = NULL;
    int hashes = 0, wide = 0;
    long save_frame = -1, load_frame = -1; const char *save_path = NULL, *load_path = NULL;
    static long poke_from[64], poke_to[64]; static uint16_t poke_addr[64]; static uint8_t poke_val[64]; int npoke = 0;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "-i") && i + 1 < argc) inputs = argv[++i];
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) shots = argv[++i];
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) outdir = argv[++i];
        else if (!strcmp(argv[i], "-h")) hashes = 1;
        else if (!strcmp(argv[i], "-W") && i + 1 < argc) wide = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-X") && i + 1 < argc) ws_spawn_extra = atoi(argv[++i]);   /* widescreen spawning */
        else if (!strcmp(argv[i], "-O") && i + 1 < argc) nes_overclock_lines = atoi(argv[++i]);   /* extra CPU lines per frame */
        else if (!strcmp(argv[i], "-n")) nmi_trace = trace_nmi;
        else if (!strcmp(argv[i], "-S") && i + 2 < argc) { save_frame = atol(argv[++i]); save_path = argv[++i]; }
        else if (!strcmp(argv[i], "-L") && i + 2 < argc) { load_frame = atol(argv[++i]); load_path = argv[++i]; }
        else if (!strcmp(argv[i], "-w") && i + 1 < argc) wav = argv[++i];
        else if (!strcmp(argv[i], "-p") && i + 1 < argc && npoke < 64) {
            /* -p FROM-TO:ADDR=VAL (hex addr/val) : write RAM before each frame in [FROM, TO] */
            long f0, f1; unsigned ad, vv;
            if (sscanf(argv[++i], "%ld-%ld:%x=%x", &f0, &f1, &ad, &vv) == 4) {
                poke_from[npoke] = f0; poke_to[npoke] = f1; poke_addr[npoke] = (uint16_t)ad; poke_val[npoke++] = (uint8_t)vv;
            }
        }
    }
    long in_frame[4096]; uint8_t in_pad[4096]; int nin = 0;
    if (inputs) {
        FILE *f = fopen(inputs, "r");
        if (!f) { perror(inputs); return 1; }
        char btn[64];
        while (nin < 4096 && fscanf(f, "%ld %63s", &in_frame[nin], btn) == 2) in_pad[nin++] = parse_buttons(btn);
        fclose(f);
    }
#ifdef RECOMP
    cpu_run_until = cpu_run_until_recomp;
#endif
    if (getenv("TRACE_ROUTINE")) { extern uint16_t trace_routine_pc; trace_routine_pc = (uint16_t)strtol(getenv("TRACE_ROUTINE"), NULL, 16); }
    static uint32_t ws_buffer[(256 + 2 * 128) * 240];
    if (wide) { n->ws_margin = wide; n->ws_fb = ws_buffer; ws_check = 1; }
    nes_reset(n);
    FILE *wf = NULL; uint32_t wav_samples = 0;
    if (wav) { wf = fopen(wav, "wb"); uint8_t hdr[44] = {0}; fwrite(hdr, 1, 44, wf); }
    int k = 0;
    for (long fr = 0; fr < frames; fr++) {
        cur_frame = fr;
        if (fr == load_frame && nes_load_state(n, load_path)) { fprintf(stderr, "cannot load %s\n", load_path); return 1; }
        while (k < nin && in_frame[k] <= fr) n->pad[0] = in_pad[k++];
        for (int q = 0; q < npoke; q++)
            if (fr >= poke_from[q] && fr <= poke_to[q]) nes_write(n, poke_addr[q], poke_val[q]);
        nes_run_frame(n);
        if (getenv("OBJ_LOG")) {                 /* debugging: screen X of every object when it appears */
            static uint8_t was[16];
            for (int s2 = 4; s2 < 16; s2++) {
                int act = n->ram[0x600 + s2] & 1;
                if (act && !was[s2]) fprintf(stderr, "spawn type=%02X x=%d frame=%ld slot=%d\n", n->ram[0x640 + s2], (int16_t)(n->ram[0x610 + s2] | (n->ram[0x590 + s2] << 8)), fr, s2);
                if (!act && was[s2]) fprintf(stderr, "gone slot=%d frame=%ld x=%d\n", s2, fr, (int16_t)(n->ram[0x610 + s2] | (n->ram[0x590 + s2] << 8)));
                was[s2] = (uint8_t)act;
            }
        }
        if (fr == save_frame) nes_save_state(n, save_path);
        if (wf) { fwrite(n->apu.buf, 2, n->apu.buf_len, wf); wav_samples += n->apu.buf_len; }
        if (hashes) printf("%ld %08X pc=%04X st=%02X/%02X area=%02X\n", fr, nes_ram_hash(n), n->pc,
                           n->ram[0x70], n->ram[0x71], n->ram[0xD2]);
        char key[32]; snprintf(key, sizeof key, ",%ld,", fr);
        char list[1024]; snprintf(list, sizeof list, ",%s,", shots);
        if (getenv("RAM_WATCH")) {                   /* RAM_WATCH=B2,B3,610: those bytes after every frame */
            char wl[256]; snprintf(wl, sizeof wl, "%s", getenv("RAM_WATCH"));
            fprintf(stderr, "ram %ld", fr);
            for (char *tok = strtok(wl, ","); tok; tok = strtok(NULL, ",")) fprintf(stderr, " %s=%02X", tok, n->ram[strtol(tok, NULL, 16) & 0x7FF]);
            fputc(10, stderr);
        }
        if (getenv("OAM_DUMP") && fr == atol(getenv("OAM_DUMP"))) {
            for (int i = 0; i < 64; i++) if (n->oam[i * 4] < 0xF0) fprintf(stderr, "oam %2d y=%3d t=%02X a=%02X x=%3d\n", i, n->oam[i*4], n->oam[i*4+1], n->oam[i*4+2], n->oam[i*4+3]);
            for (int s = 1; s < 16; s++) if (n->ws_obj_shown[s].drawn) fprintf(stderr, "obj %2d x=%d y=%d frame=%02X flags=%02X\n", s, n->ws_obj_shown[s].x, n->ws_obj_shown[s].y, n->ws_obj_shown[s].frame, n->ws_obj_shown[s].flags);
        }
        long r_lo, r_hi;                            /* "-s FROM-TO": every frame in a range */
        int in_range = sscanf(shots, "%ld-%ld", &r_lo, &r_hi) == 2 && fr >= r_lo && fr <= r_hi;
        if (in_range || strstr(list, key)) {
            char path[512]; snprintf(path, sizeof path, "%s/frame_%05ld.ppm", outdir, fr);
            ppu_write_ppm(n, path);
            if (wide) {
                static uint32_t wbuf[(256 + 2 * 128) * 240];
                if (getenv("WS_OLD")) { ws_render(n, wbuf, wide); ws_render_objects(n, wbuf, wide); }   /* previous method */
                else memcpy(wbuf, n->ws_fb, sizeof(uint32_t) * (256 + 2 * wide) * 240);   /* sprites drawn during the frame */
                snprintf(path, sizeof path, "%s/frame_%05ld_wide.ppm", outdir, fr);
                FILE *wf2 = fopen(path, "wb");
                fprintf(wf2, "P6\n%d 240\n255\n", 256 + 2 * wide);
                for (int i = 0; i < (256 + 2 * wide) * 240; i++) { uint8_t px[3] = { (uint8_t)(wbuf[i] >> 16), (uint8_t)(wbuf[i] >> 8), (uint8_t)wbuf[i] }; fwrite(px, 1, 3, wf2); }
                fclose(wf2);
                fprintf(stderr, "frame %ld widescreen self-check: %d/1000 playfield pixels match the PPU\n", fr, ws_selftest(n));
            }
        }
    }
    if (getenv("WS_COLSTATS")) {
        extern long long ws_col_bad[256], ws_col_n[256];
        for (int x = 0; x < 256; x++) if (ws_col_n[x]) fprintf(stderr, "col %3d miss %5.1f%%\n", x, 100.0 * ws_col_bad[x] / ws_col_n[x]);
    }
    if (wf) {                                       /* finish the RIFF header: 44.1 kHz mono 16-bit */
        uint32_t data = wav_samples * 2, riff = data + 36, sr = 44100, br = 88200, fmt = 16;
        uint16_t pcm = 1, ch = 1, ba = 2, bits = 16;
        fseek(wf, 0, SEEK_SET);
        fwrite("RIFF", 1, 4, wf); fwrite(&riff, 4, 1, wf); fwrite("WAVEfmt ", 1, 8, wf); fwrite(&fmt, 4, 1, wf);
        fwrite(&pcm, 2, 1, wf); fwrite(&ch, 2, 1, wf); fwrite(&sr, 4, 1, wf); fwrite(&br, 4, 1, wf);
        fwrite(&ba, 2, 1, wf); fwrite(&bits, 2, 1, wf); fwrite("data", 1, 4, wf); fwrite(&data, 4, 1, wf);
        fclose(wf);
    }
    fprintf(stderr, "ran %ld frames, %llu cycles, state $70=%02X $71=%02X area $D2=%02X\n",
            frames, (unsigned long long)n->cycles, n->ram[0x70], n->ram[0x71], n->ram[0xD2]);
#ifdef RECOMP
    fprintf(stderr, "recompiled core: %llu instructions fell back to the interpreter (%u from RAM)\n", recomp_fallback_steps, fallback_ram);
    fprintf(stderr, "oracle-checked hand-written calls: %llu run, %llu left to the original (could be interrupted)\n",
            oracle_calls, oracle_skipped);
    if (getenv("FALLBACK_LOG")) {
        FILE *f = fopen(getenv("FALLBACK_LOG"), "w");
        for (int b = 0; b < 16; b++) for (int a = 0; a < 0x8000; a++)
            if (fallback_count[b][a]) fprintf(f, "%X %04X %u\n", b, a + 0x8000, fallback_count[b][a]);
        fclose(f);
    }
#endif
    return 0;
}

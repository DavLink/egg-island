/* NES APU emulation for the port: 2 pulse, triangle, noise, 4-step/5-step frame sequencer, nonlinear mix. */
#include "apu.h"
#include <string.h>

static const uint8_t length_table[32] = {
    10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30 };
static const uint8_t duty_table[4][8] = {
    {0,1,0,0,0,0,0,0}, {0,1,1,0,0,0,0,0}, {0,1,1,1,1,0,0,0}, {1,0,0,1,1,1,1,1} };
static const uint8_t tri_table[32] = {
    15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15 };
static const uint16_t noise_period[16] = { 4,8,16,32,64,96,128,160,202,254,380,508,762,1016,2034,4068 };

static float pulse_mix[31], tnd_mix[203];
static void quarter_frame(APU *a);
static void half_frame(APU *a);
void apu_init(APU *a, int sample_rate) {
    memset(a, 0, sizeof *a);
    a->ch[3].lfsr = 1;
    a->cycles_per_sample = 1789773.0 / sample_rate;
    for (int i = 1; i < 31; i++) pulse_mix[i] = (float)(95.52 / (8128.0 / i + 100.0));       /* nonlinear DAC */
    for (int i = 1; i < 203; i++) tnd_mix[i] = (float)(163.67 / (24329.0 / i + 100.0));
    const double pi = 3.14159265358979, dt = 1.0 / sample_rate;
    a->hp90_k = (1.0 / (2 * pi * 90)) / (1.0 / (2 * pi * 90) + dt);
    a->hp440_k = (1.0 / (2 * pi * 440)) / (1.0 / (2 * pi * 440) + dt);
    a->lp_k = dt / (1.0 / (2 * pi * 14000) + dt);
}

void apu_write(APU *a, uint16_t addr, uint8_t v) {
    if (addr == 0x4015) {
        for (int i = 0; i < 4; i++) { a->ch[i].enabled = (v >> i) & 1; if (!a->ch[i].enabled) a->ch[i].length = 0; }
        return;
    }
    if (addr == 0x4017) {
        a->frame_mode = v >> 7; a->irq_inhibit = (v >> 6) & 1; a->frame_cycle = 0;
        if (a->frame_mode) { quarter_frame(a); half_frame(a); }   /* 5-step mode clocks everything at once */
        return;
    }
    if (addr > 0x400F) return;                        /* DMC unused */
    int i = (addr - 0x4000) >> 2, r = addr & 3;
    ApuChannel *c = &a->ch[i];
    if (i < 2) {
        switch (r) {
        case 0: c->duty = v >> 6; c->len_halt = (v >> 5) & 1; c->const_vol = (v >> 4) & 1; c->vol = v & 15; break;
        case 1:                                      /* sweep: enable, period, negate, shift */
            c->sweep_en = v >> 7; c->sweep_period = (v >> 4) & 7; c->sweep_neg = (v >> 3) & 1;
            c->sweep_shift = v & 7; c->sweep_reload = 1;
            break;
        case 2: c->timer_period = (c->timer_period & 0x700) | v; break;
        case 3: c->timer_period = (c->timer_period & 0xFF) | ((v & 7) << 8);
                if (c->enabled) c->length = length_table[v >> 3];
                c->duty_pos = 0; c->env_start = 1; break;
        }
    } else if (i == 2) {
        switch (r) {
        case 0: c->len_halt = v >> 7; c->lin_reload = v & 0x7F; break;
        case 2: c->timer_period = (c->timer_period & 0x700) | v; break;
        case 3: c->timer_period = (c->timer_period & 0xFF) | ((v & 7) << 8);
                if (c->enabled) c->length = length_table[v >> 3];
                c->lin_reload_flag = 1; break;
        }
    } else {
        switch (r) {
        case 0: c->len_halt = (v >> 5) & 1; c->const_vol = (v >> 4) & 1; c->vol = v & 15; break;
        case 2: c->mode = v >> 7; c->timer_period = noise_period[v & 15]; break;
        case 3: if (c->enabled) c->length = length_table[v >> 3]; c->env_start = 1; break;
        }
    }
}

uint8_t apu_read_status(APU *a) {
    uint8_t s = 0;
    for (int i = 0; i < 4; i++) if (a->ch[i].length) s |= 1 << i;
    return s;
}

static void clock_envelope(ApuChannel *c) {
    if (c->env_start) { c->env_start = 0; c->env_decay = 15; c->env_div = c->vol; return; }
    if (c->env_div) { c->env_div--; return; }
    c->env_div = c->vol;
    if (c->env_decay) c->env_decay--; else if (c->len_halt) c->env_decay = 15;
}
static uint16_t sweep_target(ApuChannel *c, int ones_complement) {
    uint16_t d = c->timer_period >> c->sweep_shift;
    if (c->sweep_neg) return c->timer_period - d - (ones_complement ? 1 : 0);
    return c->timer_period + d;
}
static void clock_sweep(ApuChannel *c, int idx) {
    uint16_t t = sweep_target(c, idx == 0);
    if (!c->sweep_div && c->sweep_en && c->sweep_shift && c->timer_period >= 8 && t <= 0x7FF) c->timer_period = t;
    if (!c->sweep_div || c->sweep_reload) { c->sweep_div = c->sweep_period; c->sweep_reload = 0; }
    else c->sweep_div--;
}
static void quarter_frame(APU *a) {
    clock_envelope(&a->ch[0]); clock_envelope(&a->ch[1]); clock_envelope(&a->ch[3]);
    ApuChannel *t = &a->ch[2];
    if (t->lin_reload_flag) t->lin_counter = t->lin_reload; else if (t->lin_counter) t->lin_counter--;
    if (!t->len_halt) t->lin_reload_flag = 0;
}
static void half_frame(APU *a) {
    for (int i = 0; i < 4; i++) if (a->ch[i].length && !a->ch[i].len_halt) a->ch[i].length--;
    clock_sweep(&a->ch[0], 0); clock_sweep(&a->ch[1], 1);
}

static int pulse_out(ApuChannel *c, int idx) {
    if (!c->length || c->timer_period < 8 || sweep_target(c, idx == 0) > 0x7FF) return 0;
    if (!duty_table[c->duty][c->duty_pos]) return 0;
    return c->const_vol ? c->vol : c->env_decay;
}

void apu_run(APU *a, uint64_t to) {
    while (a->cpu_cycle < to) {
        a->cpu_cycle++;
        /* frame sequencer, in CPU cycles: quarter frames ~240 Hz, half frames ~120 Hz (4-step mode). The nesdev
         * step times 3728.5 / 7456.5 / ... are APU cycles, i.e. half of these. */
        a->frame_cycle++;
        uint32_t fc = a->frame_cycle;
        if (fc == 7457 || fc == 22371) quarter_frame(a);
        else if (fc == 14913) { quarter_frame(a); half_frame(a); }
        else if (!a->frame_mode && fc == 29829) { quarter_frame(a); half_frame(a); }
        else if (a->frame_mode && fc == 37281) { quarter_frame(a); half_frame(a); }
        if (fc >= (a->frame_mode ? 37282u : 29830u)) a->frame_cycle = 0;
        /* triangle timer runs every CPU cycle */
        ApuChannel *t = &a->ch[2];
        if (t->timer) t->timer--; else {
            t->timer = t->timer_period;
            if (t->length && t->lin_counter && t->timer_period >= 2) t->tri_pos = (t->tri_pos + 1) & 31;
        }
        if (a->cpu_cycle & 1) {                     /* pulse and noise timers run every other cycle */
            for (int i = 0; i < 2; i++) {
                ApuChannel *c = &a->ch[i];
                if (c->timer) c->timer--; else { c->timer = c->timer_period; c->duty_pos = (c->duty_pos + 1) & 7; }
            }
            ApuChannel *nz = &a->ch[3];
            if (nz->timer) nz->timer--; else {
                nz->timer = nz->timer_period / 2 - 1;   /* table values are CPU cycles; this timer ticks every 2 */
                uint16_t bit = (nz->lfsr ^ (nz->lfsr >> (nz->mode ? 6 : 1))) & 1;
                nz->lfsr = (nz->lfsr >> 1) | (bit << 14);
            }
        }
        /* mix every CPU cycle and average over the sample period: taking one reading per sample folds fast
         * sweeps and high notes back into audible, harsh tones (the jump and title-screen effects) */
        {
            int p = pulse_out(&a->ch[0], 0) + pulse_out(&a->ch[1], 1);
            int tr = tri_table[a->ch[2].tri_pos];
            ApuChannel *nz = &a->ch[3];
            int no = (nz->length && !(nz->lfsr & 1)) ? (nz->const_vol ? nz->vol : nz->env_decay) : 0;
            a->mix_sum += pulse_mix[p] + tnd_mix[3 * tr + 2 * no];
            a->mix_count++;
        }
        a->sample_acc += 1.0;
        if (a->sample_acc >= a->cycles_per_sample) {
            a->sample_acc -= a->cycles_per_sample;
            double x = a->mix_sum / a->mix_count;
            a->mix_sum = 0; a->mix_count = 0;
            /* the console's output stage: high-pass 90 Hz and 440 Hz, low-pass 14 kHz (first order each) */
            double y1 = a->hp90_k * (a->hp90_y + x - a->hp90_x);    a->hp90_x = x;  a->hp90_y = y1;
            double y2 = a->hp440_k * (a->hp440_y + y1 - a->hp440_x); a->hp440_x = y1; a->hp440_y = y2;
            a->lp_y += a->lp_k * (y2 - a->lp_y);
            int v = (int)(a->lp_y * 80000.0);
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            if (a->buf_len < (int)(sizeof a->buf / sizeof a->buf[0])) a->buf[a->buf_len++] = (int16_t)v;
        }
    }
}

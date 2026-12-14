/* NES APU (pulse 1/2, triangle, noise; the game never uses the DMC channel). */
#ifndef APU_H
#define APU_H
#include <stdint.h>

typedef struct {
    uint8_t enabled, duty, duty_pos, length, len_halt, const_vol, vol, env_start, env_div, env_decay;
    uint8_t sweep_en, sweep_period, sweep_neg, sweep_shift, sweep_div, sweep_reload;
    uint16_t timer, timer_period;
    uint8_t lin_counter, lin_reload, lin_reload_flag, tri_pos;   /* triangle */
    uint16_t lfsr; uint8_t mode;                                  /* noise */
} ApuChannel;

typedef struct {
    ApuChannel ch[4];               /* 0,1 pulse  2 triangle  3 noise */
    uint8_t frame_mode, irq_inhibit;
    uint32_t frame_cycle;
    uint64_t cpu_cycle;
    double sample_acc, cycles_per_sample;
    double mix_sum; int mix_count;  /* output averaged over each sample period (no aliasing from point sampling) */
    double hp90_x, hp90_y, hp440_x, hp440_y, lp_y;   /* the NES's analog output filters */
    double hp90_k, hp440_k, lp_k;
    int16_t buf[8192]; int buf_len;
} APU;

void apu_init(APU *a, int sample_rate);
void apu_write(APU *a, uint16_t addr, uint8_t v);
uint8_t apu_read_status(APU *a);
void apu_run(APU *a, uint64_t to_cpu_cycle);   /* advance to a CPU cycle count, appending samples to buf */
#endif

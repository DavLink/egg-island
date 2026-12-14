/* 6502 flag/ALU helpers shared by the interpreter (cpu.c) and the recompiled code (gen/recomp.c),
 * so both have exactly the same semantics. */
#ifndef CPU_OPS_H
#define CPU_OPS_H
#include "nes.h"

#define FC 0x01
#define FZ 0x02
#define FI 0x04
#define FD 0x08
#define FB 0x10
#define FU 0x20
#define FV 0x40
#define FN 0x80

#define SETZN(v) do { uint8_t _v = (uint8_t)(v); n->p = (n->p & ~(FZ | FN)) | (_v ? 0 : FZ) | (_v & FN); } while (0)

static inline void op_adc(NES *n, uint8_t m) {
    unsigned r = n->a + m + (n->p & FC);
    n->p = (n->p & ~(FC | FV)) | (r > 0xFF ? FC : 0) | ((~(n->a ^ m) & (n->a ^ r) & 0x80) ? FV : 0);
    n->a = (uint8_t)r; SETZN(n->a);
}
static inline void op_cmp(NES *n, uint8_t r, uint8_t m) { n->p = (n->p & ~FC) | (r >= m ? FC : 0); SETZN(r - m); }
static inline void op_bit(NES *n, uint8_t m) {
    n->p = (n->p & ~(FZ | FV | FN)) | ((n->a & m) ? 0 : FZ) | (m & (FV | FN));
}
static inline uint8_t op_asl(NES *n, uint8_t v) { n->p = (n->p & ~FC) | (v >> 7); v <<= 1; SETZN(v); return v; }
static inline uint8_t op_lsr(NES *n, uint8_t v) { n->p = (n->p & ~FC) | (v & 1); v >>= 1; SETZN(v); return v; }
static inline uint8_t op_rol(NES *n, uint8_t v) {
    uint8_t c = n->p & FC;
    n->p = (n->p & ~FC) | (v >> 7); v = (uint8_t)(v << 1) | c; SETZN(v);
    return v;
}
static inline uint8_t op_ror(NES *n, uint8_t v) {
    uint8_t c = n->p & FC;
    n->p = (n->p & ~FC) | (v & 1); v = (v >> 1) | (c << 7); SETZN(v);
    return v;
}
#endif

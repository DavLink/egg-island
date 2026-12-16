/* 6502 interpreter (official opcodes) - the reference CPU for the port. */
#include "nes.h"
#include <stdio.h>
#include <stdlib.h>

#include "cpu_ops.h"

const uint8_t base_cycles[256] = {
/*0*/ 7,6,0,0,0,3,5,0,3,2,2,0,0,4,6,0,
/*1*/ 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/*2*/ 6,6,0,0,3,3,5,0,4,2,2,0,4,4,6,0,
/*3*/ 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/*4*/ 6,6,0,0,0,3,5,0,3,2,2,0,3,4,6,0,
/*5*/ 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/*6*/ 6,6,0,0,0,3,5,0,4,2,2,0,5,4,6,0,
/*7*/ 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/*8*/ 0,6,0,0,3,3,3,0,2,0,2,0,4,4,4,0,
/*9*/ 2,6,0,0,4,4,4,0,2,5,2,0,0,5,0,0,
/*A*/ 2,6,2,0,3,3,3,0,2,2,2,0,4,4,4,0,
/*B*/ 2,5,0,0,4,4,4,0,2,4,2,0,4,4,4,0,
/*C*/ 2,6,0,0,3,3,5,0,2,2,2,0,4,4,6,0,
/*D*/ 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/*E*/ 2,6,0,0,3,3,5,0,2,2,2,0,4,4,6,0,
/*F*/ 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
};

#define RD(a) nes_read(n, (uint16_t)(a))
#define WR(a, v) nes_write(n, (uint16_t)(a), (uint8_t)(v))
#define PUSH(v) WR(0x100 + n->s--, (v))
#define PULL() RD(0x100 + ++n->s)

static int extra;
/* widescreen patches (ws_patches.txt -> gen/ws_table.c): the same hooks and operand overrides the recompiled
 * code gets, applied here so the interpreter-only build has every widescreen feature */
static int imm_ovr = -1;                           /* >= 0: value of the next immediate operand */
static uint8_t imm8(NES *n) {
    if (imm_ovr >= 0) { uint8_t v = (uint8_t)imm_ovr; imm_ovr = -1; n->pc++; return v; }
    return RD(n->pc++);
}
static uint8_t patch_map[8192];
static void patches_init(void) {
    static int done;
    if (done) return;
    done = 1;
    for (int i = 0; i < ws_patch_count; i++) {
        uint16_t a = ws_patches[i].addr;
        patch_map[a >> 3] |= (uint8_t)(1 << (a & 7));
    }
}
static void apply_patches(NES *n) {
    for (int i = 0; i < ws_patch_count; i++) {
        const WsPatch *p = &ws_patches[i];
        if (p->addr != n->pc || prg_bank_of(n, n->pc) != p->bank) continue;
        if (p->kind == WS_HOOK) ((void (*)(NES *))p->fn)(n);
        /* gameplay options: always consulted, each function returns the original behaviour when its option is off */
        else if (p->kind == WS_OPTJUMP) { uint16_t t = ((uint16_t (*)(NES *))p->fn)(n); if (t) { n->pc = t; return; } }
        else if (p->kind == WS_OPTIMM) imm_ovr = ((uint8_t (*)(NES *))p->fn)(n);
        else if (!ws_spawn_extra) continue;
        else if (p->kind == WS_WSHOOK) ((void (*)(NES *))p->fn)(n);
        else if (p->kind == WS_WSJUMP) { uint16_t t = ((uint16_t (*)(NES *))p->fn)(n); if (t) { n->pc = t; return; } }
        else if (p->kind == WS_IMM) imm_ovr = ((uint8_t (*)(NES *))p->fn)(n);
    }
}
static uint16_t fetch16(NES *n) { uint16_t lo = RD(n->pc++); return lo | (RD(n->pc++) << 8); }
static uint16_t a_zp(NES *n)  { return RD(n->pc++); }
static uint16_t a_zpx(NES *n) { return (uint8_t)(RD(n->pc++) + n->x); }
static uint16_t a_zpy(NES *n) { return (uint8_t)(RD(n->pc++) + n->y); }
static uint16_t a_abs(NES *n) { return fetch16(n); }
/* indexed modes: pen = the instruction takes an extra cycle when the index crosses a page */
static uint16_t a_abx(NES *n, int pen) {
    uint16_t b = fetch16(n), e = b + n->x;
    if (pen && (b ^ e) & 0xFF00) extra++;
    return e;
}
static uint16_t a_aby(NES *n, int pen) {
    uint16_t b = fetch16(n), e = b + n->y;
    if (pen && (b ^ e) & 0xFF00) extra++;
    return e;
}
static uint16_t a_izx(NES *n) { uint8_t z = RD(n->pc++) + n->x; return RD(z) | (RD((uint8_t)(z + 1)) << 8); }
static uint16_t a_izy(NES *n, int pen) {
    uint8_t z = RD(n->pc++);
    uint16_t b = RD(z) | (RD((uint8_t)(z + 1)) << 8), e = b + n->y;
    if (pen && (b ^ e) & 0xFF00) extra++;
    return e;
}

static void branch(NES *n, int cond) {
    int8_t off = (int8_t)RD(n->pc++);
    if (cond) { uint16_t t = n->pc + off; extra += 1 + (((t ^ n->pc) & 0xFF00) ? 1 : 0); n->pc = t; }
}
void (*nmi_trace)(NES *n);
void cpu_nmi(NES *n) {
    if (nmi_trace) nmi_trace(n);
    PUSH(n->pc >> 8); PUSH(n->pc & 0xFF); PUSH((n->p & ~FB) | FU);
    n->p |= FI; n->pc = RD(0xFFFA) | (RD(0xFFFB) << 8); n->cycles += 7;
}
void cpu_irq(NES *n) {
    if (n->p & FI) return;
    PUSH(n->pc >> 8); PUSH(n->pc & 0xFF); PUSH((n->p & ~FB) | FU);
    n->p |= FI; n->pc = RD(0xFFFE) | (RD(0xFFFF) << 8); n->cycles += 7;
}

#define RMW(addrexpr, fn) do { uint16_t ad = addrexpr; WR(ad, fn(n, RD(ad))); } while (0)

int cpu_step(NES *n) {
    patches_init();
    if ((patch_map[n->pc >> 3] >> (n->pc & 7)) & 1 && !n->is_shadow) apply_patches(n);
    uint8_t op = RD(n->pc++);
    uint16_t ad; uint8_t m;
    extra = 0;
    switch (op) {
    /* loads */
    case 0xA9: n->a = imm8(n); SETZN(n->a); break;
    case 0xA5: n->a = RD(a_zp(n)); SETZN(n->a); break;
    case 0xB5: n->a = RD(a_zpx(n)); SETZN(n->a); break;
    case 0xAD: n->a = RD(a_abs(n)); SETZN(n->a); break;
    case 0xBD: n->a = RD(a_abx(n, 1)); SETZN(n->a); break;
    case 0xB9: n->a = RD(a_aby(n, 1)); SETZN(n->a); break;
    case 0xA1: n->a = RD(a_izx(n)); SETZN(n->a); break;
    case 0xB1: n->a = RD(a_izy(n, 1)); SETZN(n->a); break;
    case 0xA2: n->x = imm8(n); SETZN(n->x); break;
    case 0xA6: n->x = RD(a_zp(n)); SETZN(n->x); break;
    case 0xB6: n->x = RD(a_zpy(n)); SETZN(n->x); break;
    case 0xAE: n->x = RD(a_abs(n)); SETZN(n->x); break;
    case 0xBE: n->x = RD(a_aby(n, 1)); SETZN(n->x); break;
    case 0xA0: n->y = imm8(n); SETZN(n->y); break;
    case 0xA4: n->y = RD(a_zp(n)); SETZN(n->y); break;
    case 0xB4: n->y = RD(a_zpx(n)); SETZN(n->y); break;
    case 0xAC: n->y = RD(a_abs(n)); SETZN(n->y); break;
    case 0xBC: n->y = RD(a_abx(n, 1)); SETZN(n->y); break;
    /* stores */
    case 0x85: WR(a_zp(n), n->a); break;
    case 0x95: WR(a_zpx(n), n->a); break;
    case 0x8D: WR(a_abs(n), n->a); break;
    case 0x9D: WR(a_abx(n, 0), n->a); break;
    case 0x99: WR(a_aby(n, 0), n->a); break;
    case 0x81: WR(a_izx(n), n->a); break;
    case 0x91: WR(a_izy(n, 0), n->a); break;
    case 0x86: WR(a_zp(n), n->x); break;
    case 0x96: WR(a_zpy(n), n->x); break;
    case 0x8E: WR(a_abs(n), n->x); break;
    case 0x84: WR(a_zp(n), n->y); break;
    case 0x94: WR(a_zpx(n), n->y); break;
    case 0x8C: WR(a_abs(n), n->y); break;
    /* transfers */
    case 0xAA: n->x = n->a; SETZN(n->x); break;
    case 0xA8: n->y = n->a; SETZN(n->y); break;
    case 0x8A: n->a = n->x; SETZN(n->a); break;
    case 0x98: n->a = n->y; SETZN(n->a); break;
    case 0xBA: n->x = n->s; SETZN(n->x); break;
    case 0x9A: n->s = n->x; break;
    /* stack */
    case 0x48: PUSH(n->a); break;
    case 0x08: PUSH(n->p | FB | FU); break;
    case 0x68: n->a = PULL(); SETZN(n->a); break;
    case 0x28: n->p = (PULL() & ~FB) | FU; break;
    /* logic / arithmetic */
#define ALU(base, expr) \
    case base + 0x09: m = imm8(n); expr; break; \
    case base + 0x05: m = RD(a_zp(n)); expr; break; \
    case base + 0x15: m = RD(a_zpx(n)); expr; break; \
    case base + 0x0D: m = RD(a_abs(n)); expr; break; \
    case base + 0x1D: m = RD(a_abx(n, 1)); expr; break; \
    case base + 0x19: m = RD(a_aby(n, 1)); expr; break; \
    case base + 0x01: m = RD(a_izx(n)); expr; break; \
    case base + 0x11: m = RD(a_izy(n, 1)); expr; break;
    ALU(0x00, n->a |= m; SETZN(n->a))
    ALU(0x20, n->a &= m; SETZN(n->a))
    ALU(0x40, n->a ^= m; SETZN(n->a))
    ALU(0x60, op_adc(n, m))
    ALU(0xE0, op_adc(n, (uint8_t)~m))
    ALU(0xC0, op_cmp(n, n->a, m))
    case 0xE0: op_cmp(n, n->x, imm8(n)); break;
    case 0xE4: op_cmp(n, n->x, RD(a_zp(n))); break;
    case 0xEC: op_cmp(n, n->x, RD(a_abs(n))); break;
    case 0xC0: op_cmp(n, n->y, imm8(n)); break;
    case 0xC4: op_cmp(n, n->y, RD(a_zp(n))); break;
    case 0xCC: op_cmp(n, n->y, RD(a_abs(n))); break;
    case 0x24: m = RD(a_zp(n)); goto bit;
    case 0x2C: m = RD(a_abs(n));
    bit: op_bit(n, m); break;
    /* inc / dec */
    case 0xE6: ad = a_zp(n); m = RD(ad) + 1; WR(ad, m); SETZN(m); break;
    case 0xF6: ad = a_zpx(n); m = RD(ad) + 1; WR(ad, m); SETZN(m); break;
    case 0xEE: ad = a_abs(n); m = RD(ad) + 1; WR(ad, m); SETZN(m); break;
    case 0xFE: ad = a_abx(n, 0); m = RD(ad) + 1; WR(ad, m); SETZN(m); break;
    case 0xC6: ad = a_zp(n); m = RD(ad) - 1; WR(ad, m); SETZN(m); break;
    case 0xD6: ad = a_zpx(n); m = RD(ad) - 1; WR(ad, m); SETZN(m); break;
    case 0xCE: ad = a_abs(n); m = RD(ad) - 1; WR(ad, m); SETZN(m); break;
    case 0xDE: ad = a_abx(n, 0); m = RD(ad) - 1; WR(ad, m); SETZN(m); break;
    case 0xE8: n->x++; SETZN(n->x); break;
    case 0xC8: n->y++; SETZN(n->y); break;
    case 0xCA: n->x--; SETZN(n->x); break;
    case 0x88: n->y--; SETZN(n->y); break;
    /* shifts */
    case 0x0A: n->a = op_asl(n, n->a); break;
    case 0x4A: n->a = op_lsr(n, n->a); break;
    case 0x2A: n->a = op_rol(n, n->a); break;
    case 0x6A: n->a = op_ror(n, n->a); break;
#define SHIFT(base, fn) \
    case base + 0x06: RMW(a_zp(n), op_##fn); break; \
    case base + 0x16: RMW(a_zpx(n), op_##fn); break; \
    case base + 0x0E: RMW(a_abs(n), op_##fn); break; \
    case base + 0x1E: RMW(a_abx(n, 0), op_##fn); break;
    SHIFT(0x00, asl)
    SHIFT(0x40, lsr)
    SHIFT(0x20, rol)
    SHIFT(0x60, ror)
    /* jumps */
    case 0x4C: n->pc = fetch16(n); break;
    case 0x6C: ad = fetch16(n); n->pc = RD(ad) | (RD((ad & 0xFF00) | ((ad + 1) & 0xFF)) << 8); break;
    case 0x20: ad = fetch16(n); n->pc--; PUSH(n->pc >> 8); PUSH(n->pc & 0xFF); n->pc = ad; break;
    case 0x60: n->pc = PULL(); n->pc |= PULL() << 8; n->pc++; break;
    case 0x40: n->p = (PULL() & ~FB) | FU; n->pc = PULL(); n->pc |= PULL() << 8; break;
    case 0x00: n->pc++; PUSH(n->pc >> 8); PUSH(n->pc & 0xFF); PUSH(n->p | FB | FU); n->p |= FI;
               n->pc = RD(0xFFFE) | (RD(0xFFFF) << 8); break;
    /* branches */
    case 0x10: branch(n, !(n->p & FN)); break;
    case 0x30: branch(n, n->p & FN); break;
    case 0x50: branch(n, !(n->p & FV)); break;
    case 0x70: branch(n, n->p & FV); break;
    case 0x90: branch(n, !(n->p & FC)); break;
    case 0xB0: branch(n, n->p & FC); break;
    case 0xD0: branch(n, !(n->p & FZ)); break;
    case 0xF0: branch(n, n->p & FZ); break;
    /* flags */
    case 0x18: n->p &= ~FC; break;
    case 0x38: n->p |= FC; break;
    case 0x58: n->p &= ~FI; break;
    case 0x78: n->p |= FI; break;
    case 0xB8: n->p &= ~FV; break;
    case 0xD8: n->p &= ~FD; break;
    case 0xF8: n->p |= FD; break;
    case 0xEA: break;
    default:
        fprintf(stderr, "illegal opcode %02X at %04X (bank %X)\n", op, n->pc - 1, prg_bank_of(n, n->pc - 1));
        exit(2);
    }
    int c = base_cycles[op] + extra;
    n->cycles += c;
    return c;
}

uint16_t trace_routine_pc;                    /* debugging: time calls of one routine (0 = off) */
static int trace_depth = -1; static uint64_t trace_start;
void cpu_run_until_interp(NES *n, uint64_t cycle) {
    while (n->cycles < cycle) {
        if (n->nmi_pending) { n->nmi_pending = 0; cpu_nmi(n); continue; }
        if (n->irq_pending && !(n->p & FI)) { cpu_irq(n); continue; }
        if (trace_routine_pc) {
            if (n->pc == trace_routine_pc && trace_depth < 0) { trace_depth = n->s; trace_start = n->cycles; }
            else if (trace_depth >= 0 && n->s == trace_depth && nes_read(n, n->pc) == 0x60) {
                cpu_step(n);
                fprintf(stderr, "routine %04X start=%llu end=%llu\n", trace_routine_pc,
                        (unsigned long long)trace_start, (unsigned long long)n->cycles);
                trace_depth = -1;
                continue;
            }
        }
        cpu_step(n);
    }
}
void (*cpu_run_until)(NES *n, uint64_t cycle) = cpu_run_until_interp;

/* run a 6502 subroutine to its RTS with the interpreter, as if called by a JSR at jsr_site */
void cpu_call_interp(NES *n, uint16_t target, uint16_t jsr_site) {
    uint16_t ret = (uint16_t)(jsr_site + 2);
    uint8_t s_before = n->s;
    PUSH(ret >> 8); PUSH(ret & 0xFF);
    n->cycles += 6;
    n->pc = target;
    while (!(n->pc == (uint16_t)(ret + 1) && n->s == s_before)) cpu_step(n);
}

/* Oracle for larger hand-written routines.
 *
 * hw_oracle(): before a hand-written routine runs, the ORIGINAL routine is executed by the reference
 * interpreter on a copy of the machine ("shadow"). That gives the exact cycle cost (charged to the real
 * machine afterwards) and, with ORACLE_VERIFY=1 in the environment, the expected machine state, which the
 * hand-written result must match exactly (RAM, CPU registers, PPU, mapper, controller state).
 *
 * The generated code sets n->pc to the routine's entry before calling hw_oracle (n->pc is otherwise not
 * kept up to date inside a bank).
 * The routine is considered finished when it returns past its entry stack level (an RTS/RTI executed at
 * the entry S) or, for behaviour-script opcodes, when control comes back to end_pc at the entry S.
 *
 * call6502(): lets hand-written code call a not-yet-rewritten 6502 subroutine. It pushes the same return
 * address the original JSR would (jsr_site + 2) and runs the subroutine with the reference interpreter. */
#include "cpu_ops.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

#define MACHINE_BYTES offsetof(NES, apu)

static int verify = -1;
unsigned long long oracle_calls, oracle_skipped;

static int run_shadow(NES *sh, uint8_t s0, uint16_t end_pc) {
    for (long steps = 0; steps < 4000000; steps++) {
        if (end_pc && steps && sh->pc == end_pc && sh->s == s0) return 1;
        uint8_t op = nes_read(sh, sh->pc);
        int returning = (op == 0x60 || op == 0x40) && sh->s == s0;
        cpu_step(sh);
        if (returning) return 1;
    }
    return 0;
}

void recomp_run_to(NES *n, uint16_t ret_pc, uint8_t ret_s);
/* tail6502(): a JMP to unconverted code that ends with that code's RTS to our caller */
void tail6502(NES *n, uint16_t target) {
    uint16_t ret = (uint16_t)(n->ram[0x100 + (uint8_t)(n->s + 1)] | (n->ram[0x100 + (uint8_t)(n->s + 2)] << 8));
    n->cycles += 3;                                   /* the JMP */
    n->pc = target;
    recomp_run_to(n, (uint16_t)(ret + 1), (uint8_t)(n->s + 2));
}
void call6502(NES *n, uint16_t target, uint16_t jsr_site) {
    uint16_t ret = (uint16_t)(jsr_site + 2);
    uint8_t s_before = n->s;
    n->ram[0x100 + n->s--] = (uint8_t)(ret >> 8);
    n->ram[0x100 + n->s--] = (uint8_t)ret;
    n->cycles += 6;                                   /* the JSR itself */
    n->pc = target;
    /* through the recompiled code, so hand-written routines called from here are used too */
    recomp_run_to(n, (uint16_t)(ret + 1), s_before);
}

static void report(const char *name, NES *got, NES *want) {
    fprintf(stderr, "ORACLE MISMATCH in %s\n", name);
    fprintf(stderr, "  regs got  A=%02X X=%02X Y=%02X S=%02X P=%02X PC=%04X\n",
            got->a, got->x, got->y, got->s, got->p, got->pc);
    fprintf(stderr, "  regs want A=%02X X=%02X Y=%02X S=%02X P=%02X PC=%04X\n",
            want->a, want->x, want->y, want->s, want->p, want->pc);
    int shown = 0;
    for (int i = 0; i < 0x800 && shown < 24; i++)
        if (got->ram[i] != want->ram[i]) {
            fprintf(stderr, "  ram[%03X] got %02X want %02X\n", i, got->ram[i], want->ram[i]);
            shown++;
        }
    if (memcmp(got->vram, want->vram, sizeof got->vram)) fprintf(stderr, "  VRAM differs\n");
    if (memcmp(got->palette, want->palette, sizeof got->palette)) fprintf(stderr, "  palette differs\n");
    if (memcmp(got->oam, want->oam, sizeof got->oam)) fprintf(stderr, "  OAM differs\n");
    if (memcmp(got->regs, want->regs, sizeof got->regs) || got->bank_select != want->bank_select)
        fprintf(stderr, "  mapper differs\n");
    if (got->v != want->v || got->t != want->t || got->w != want->w || got->ppuctrl != want->ppuctrl)
        fprintf(stderr, "  PPU registers differ\n");
}

/* HW_DISABLE="hw_A,hw_B" turns individual hand-written routines off (to test nested ones) */
static int disabled(const char *name) {
    const char *d = getenv("HW_DISABLE");
    if (!d) return 0;
    size_t l = strlen(name);
    for (const char *p = strstr(d, name); p; p = strstr(p + 1, name))
        if ((p == d || p[-1] == ',') && (p[l] == 0 || p[l] == ',')) return 1;
    return 0;
}

static NES shadow_stack[8];                           /* one shadow per nesting level */
static int depth;
static int hw_oracle_at(NES *n, NES *shp, void (*fn)(NES *), const char *name, int io_class, uint64_t until,
                        uint16_t end_pc);
int hw_oracle(NES *n, void (*fn)(NES *), const char *name, int io_class, uint64_t until, uint16_t end_pc) {
    if (depth >= 8) return 0;
    depth++;
    int r = hw_oracle_at(n, &shadow_stack[depth - 1], fn, name, io_class, until, end_pc);
    depth--;
    return r;
}
static int hw_oracle_at(NES *n, NES *shp, void (*fn)(NES *), const char *name, int io_class, uint64_t until,
                        uint16_t end_pc) {
#define sh (*shp)
    if (verify < 0) verify = getenv("ORACLE_VERIFY") != NULL;
    if (disabled(name)) return 0;
    /* widescreen patches (ws_patches.txt) live in the generated code of these routines: run that instead */
    extern int ws_spawn_extra;
    if (ws_spawn_extra && (!strcmp(name, "hw_ObjectSpawner") || !strcmp(name, "hw_Op_WaitUntilOnScreen"))) return 0;
    {   /* debugging aid: ORACLE_MAX=<n> lets only the first n hand-written calls run */
        static long max = -2, count = 0;
        if (max == -2) max = getenv("ORACLE_MAX") ? atol(getenv("ORACLE_MAX")) : -1;
        if (max >= 0 && count >= max) return 0;
        count++;
    }
    static ApuWriteLog want_log, got_log;              /* used by the outermost oracle call only */
    int outer = depth == 1;
    memcpy(&sh, n, MACHINE_BYTES);
    sh.is_shadow = 1; sh.nmi_pending = 0; sh.irq_pending = 0;
    if (outer) { want_log.len = 0; apu_shadow_log = &want_log; }
    int done = run_shadow(&sh, n->s, end_pc);
    if (outer) apu_shadow_log = NULL;
    if (!done) { oracle_skipped++; return 0; }
    uint64_t limit = io_class ? (n->io_safe_cycle ? n->io_safe_cycle : until) : n->nmi_cycle;
    if (sh.cycles > limit) { oracle_skipped++; return 0; }   /* the original could be interrupted: run it as is */
    int saved_nmi = n->nmi_pending, saved_irq = n->irq_pending;
    uint64_t start_cycle = n->cycles;
    n->nmi_pending = 0; n->irq_pending = 0;
    if (outer) { got_log.len = 0; apu_capture = &got_log; }
    fn(n);
    if (outer) apu_capture = NULL;
    n->nmi_pending = saved_nmi; n->irq_pending = saved_irq;
    if (outer) {
        /* same APU writes as the original, applied at the original's cycle times */
        if (verify) {
            int same = got_log.len == want_log.len;
            for (int i = 0; same && i < got_log.len; i++)
                same = got_log.w[i].addr == want_log.w[i].addr && got_log.w[i].val == want_log.w[i].val;
            if (!same) {
                fprintf(stderr, "ORACLE MISMATCH in %s: APU writes differ (%d vs %d)\n",
                        name, got_log.len, want_log.len);
                for (int i = 0; i < got_log.len || i < want_log.len; i++)
                    fprintf(stderr, "  #%d got %04X=%02X  want %04X=%02X\n", i,
                            i < got_log.len ? got_log.w[i].addr : 0, i < got_log.len ? got_log.w[i].val : 0,
                            i < want_log.len ? want_log.w[i].addr : 0, i < want_log.len ? want_log.w[i].val : 0);
                report(name, n, &sh);
                exit(3);
            }
        }
        for (int i = 0; i < want_log.len; i++) {
            if (!apu_frozen) apu_run(&n->apu, want_log.w[i].cycle);
            apu_write(&n->apu, want_log.w[i].addr, want_log.w[i].val);
        }
    }
    n->cycles = sh.cycles;
    /* leftover bytes below S (return addresses of internal JSRs) are not behaviour: take the original's */
    if (n->s == sh.s) memcpy(&n->ram[0x100], &sh.ram[0x100], (size_t)n->s + 1);
    oracle_calls++;
    if (getenv("ORACLE_LOG"))
        fprintf(stderr, "oracle %s start=%llu end=%llu nmi_cycle=%llu until=%llu\n", name,
                (unsigned long long)start_cycle, (unsigned long long)sh.cycles,
                (unsigned long long)n->nmi_cycle, (unsigned long long)until);
    if (verify) {
        sh.is_shadow = 0;
        sh.nmi_pending = n->nmi_pending; sh.irq_pending = n->irq_pending;
        if (memcmp(n, &sh, MACHINE_BYTES)) { report(name, n, &sh); exit(3); }
    }
    return 1;
}
#undef sh

"""Regenerate disasm/bankA.asm .. bankF.asm from the ROM, with every entry point found so far.

Usage: python -I build_disasm.py ROM [OUTDIR]

Entry points (all read from the ROM, nothing hard-coded except the table addresses):
  bank F ($E000): vectors $FFFA-$FFFF, the API JMP table $FF60-$FFD2, the game-state table $F27F,
                  the gameplay sub-state table $F2F6
  bank E ($C000): JMP table at $C006
  banks A-D ($A000): 13-slot JMP table at $A006
  bank C also: behaviour-script opcode handler table $A02E (103 opcodes)
"""
import os, sys, contextlib, io
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dis6502

def entry_plan(banks):
    """{bank: (base, sorted entry list)} for the code banks A-F."""
    def rd(bank, base):
        m = banks[bank]
        return lambda a: m[a - base] | m[a - base + 1] << 8
    F = rd(15, 0xE000)
    f_entries = [F(0xFFFA), F(0xFFFC), F(0xFFFE)]
    a = 0xFF60
    while banks[15][a - 0xE000] == 0x4C:
        f_entries += [a, F(a + 1)]; a += 3
    f_entries += [F(0xF27F + 2 * i) for i in range(13)]
    f_entries += [F(0xF2F6 + 2 * i) for i in range(12)]

    def jmp_table(bank, base, at, n):
        """the JMP stubs themselves and their targets"""
        r = rd(bank, base)
        out = []
        for i in range(n):
            if banks[bank][at + 3 * i - base] == 0x4C:
                out += [at + 3 * i, r(at + 3 * i + 1)]
        return out

    plan = {15: (0xE000, f_entries),
            14: (0xC000, jmp_table(14, 0xC000, 0xC006, 15))}
    for b in (10, 11, 12, 13):
        plan[b] = (0xA000, jmp_table(b, 0xA000, 0xA006, 13))
    C = rd(12, 0xA000)
    plan[12][1].extend(C(0xA02E + 2 * i) for i in range(0x67))
    # hand-vetted extra entries ("C bank addr" lines in symbols.txt)
    sym = os.path.join(os.path.dirname(os.path.abspath(__file__)), "symbols.txt")
    for line in open(sym, encoding="utf-8"):
        f = line.split("#", 1)[0].split(";", 1)[0].split()
        if len(f) >= 3 and f[0] == "C" and int(f[1], 16) in plan:
            plan[int(f[1], 16)][1].append(int(f[2], 16))
    plan = {b: (base, {e for e in ent if base <= e < base + 0x2000}) for b, (base, ent) in plan.items()}
    word_tables = {b: {} for b in plan}
    # iterate: trace, find computed-jump tables, add their targets, until nothing new
    while True:
        new = 0
        for b, (base, ent) in plan.items():
            code, _, _ = dis6502.disasm(banks, b, base, sorted(ent))
            for tbl in find_jump_tables(code):
                if not base <= tbl < base + 0x2000 or tbl in word_tables[b]:
                    continue
                targets = table_targets(banks[b], base, tbl)
                word_tables[b][tbl] = len(targets)
                for t in targets:
                    if t not in ent:
                        ent.add(t); new += 1
        if not new:
            break
    entry_plan.word_tables = word_tables
    return {b: (base, sorted(ent)) for b, (base, ent) in plan.items()}

def find_jump_tables(code):
    """Table addresses of the idiom  LDA tbl,X|Y / STA zp / LDA tbl+1,X|Y / STA zp+1 / JMP (zp)."""
    found = []
    for pc, (n, ins, tgt) in code.items():
        if isinstance(ins, str) or ins[0] != "JMP" or ins[1] != "ind":
            continue
        ptr = ins[2]
        seq, p = [], pc
        back = sorted(a for a in code if a < pc)[-6:]
        for a in back:
            i = code[a][1]
            if not isinstance(i, str): seq.append(i)
        lo = [i[2] for i in seq if i[0] == "LDA" and i[1] in ("abx", "aby")]
        st = [i[2] for i in seq if i[0] == "STA" and i[1] == "zp"]
        if len(lo) >= 2 and lo[-1] == lo[-2] + 1 and ptr in st and ptr + 1 in st:
            found.append(lo[-2])
    return found

def table_targets(mem, base, tbl):
    """Words from tbl while they point inside the bank and before the lowest target seen."""
    out, a, limit = [], tbl, base + 0x2000
    while a + 1 < limit:
        w = mem[a - base] | mem[a - base + 1] << 8
        if not (base <= w < base + 0x2000):
            break
        out.append(w)
        if w > tbl:
            limit = min(limit, w)
        a += 2
    return out

def main(rom, outdir):
    banks = dis6502.load(rom)
    plan = entry_plan(banks)
    os.makedirs(outdir, exist_ok=True)
    for b, (base, entries) in sorted(plan.items()):
        buf = io.StringIO()
        old = sys.argv
        sys.argv = ["dis6502.py", rom, str(b), "%04X" % base] + ["%04X" % e for e in entries]
        with contextlib.redirect_stdout(buf):
            exec(compile(open(dis6502.__file__).read(), dis6502.__file__, "exec"), {"__name__": "__main__"})
        sys.argv = old
        name = "bank%X.asm" % b
        open(os.path.join(outdir, name), "w").write(buf.getvalue())

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "disasm")

"""Minimal recursive-descent 6502 disassembler for an MMC3 iNES ROM.
Usage: python -I dis6502.py ROM BANK BASE [entry ...]
  BANK  = 8KB PRG bank index (0-15)
  BASE  = CPU address where the bank is mapped (hex)
  entry = hex CPU entry addresses (default: jump table at BASE+6)
Other banks may be given as "ctx" via --ctx BANK:BASE to resolve calls into fixed banks (not followed).
"""
import sys

OPS = {}
def op(code, mn, mode): OPS[code] = (mn, mode)
tbl = """
00 BRK imp|01 ORA izx|05 ORA zp|06 ASL zp|08 PHP imp|09 ORA imm|0A ASL acc|0D ORA abs|0E ASL abs
10 BPL rel|11 ORA izy|15 ORA zpx|16 ASL zpx|18 CLC imp|19 ORA aby|1D ORA abx|1E ASL abx
20 JSR abs|21 AND izx|24 BIT zp|25 AND zp|26 ROL zp|28 PLP imp|29 AND imm|2A ROL acc|2C BIT abs|2D AND abs|2E ROL abs
30 BMI rel|31 AND izy|35 AND zpx|36 ROL zpx|38 SEC imp|39 AND aby|3D AND abx|3E ROL abx
40 RTI imp|41 EOR izx|45 EOR zp|46 LSR zp|48 PHA imp|49 EOR imm|4A LSR acc|4C JMP abs|4D EOR abs|4E LSR abs
50 BVC rel|51 EOR izy|55 EOR zpx|56 LSR zpx|58 CLI imp|59 EOR aby|5D EOR abx|5E LSR abx
60 RTS imp|61 ADC izx|65 ADC zp|66 ROR zp|68 PLA imp|69 ADC imm|6A ROR acc|6C JMP ind|6D ADC abs|6E ROR abs
70 BVS rel|71 ADC izy|75 ADC zpx|76 ROR zpx|78 SEI imp|79 ADC aby|7D ADC abx|7E ROR abx
81 STA izx|84 STY zp|85 STA zp|86 STX zp|88 DEY imp|8A TXA imp|8C STY abs|8D STA abs|8E STX abs
90 BCC rel|91 STA izy|94 STY zpx|95 STA zpx|96 STX zpy|98 TYA imp|99 STA aby|9A TXS imp|9D STA abx
A0 LDY imm|A1 LDA izx|A2 LDX imm|A4 LDY zp|A5 LDA zp|A6 LDX zp|A8 TAY imp|A9 LDA imm|AA TAX imp|AC LDY abs|AD LDA abs|AE LDX abs
B0 BCS rel|B1 LDA izy|B4 LDY zpx|B5 LDA zpx|B6 LDX zpy|B8 CLV imp|B9 LDA aby|BA TSX imp|BC LDY abx|BD LDA abx|BE LDX aby
C0 CPY imm|C1 CMP izx|C4 CPY zp|C5 CMP zp|C6 DEC zp|C8 INY imp|C9 CMP imm|CA DEX imp|CC CPY abs|CD CMP abs|CE DEC abs
D0 BNE rel|D1 CMP izy|D5 CMP zpx|D6 DEC zpx|D8 CLD imp|D9 CMP aby|DD CMP abx|DE DEC abx
E0 CPX imm|E1 SBC izx|E4 CPX zp|E5 SBC zp|E6 INC zp|E8 INX imp|E9 SBC imm|EA NOP imp|EC CPX abs|ED SBC abs|EE INC abs
F0 BEQ rel|F1 SBC izy|F5 SBC zpx|F6 INC zpx|F8 SED imp|F9 SBC aby|FD SBC abx|FE INC abx
"""
for chunk in tbl.replace("\n", "|").split("|"):
    chunk = chunk.strip()
    if chunk:
        c, mn, mode = chunk.split()
        op(int(c, 16), mn, mode)
DISPATCH = {0xFF84, 0xEDA3}
LEN = dict(imp=1, acc=1, imm=2, zp=2, zpx=2, zpy=2, izx=2, izy=2, rel=2, abs=3, abx=3, aby=3, ind=3)
HW = {0x2000:"PPUCTRL",0x2001:"PPUMASK",0x2002:"PPUSTATUS",0x2003:"OAMADDR",0x2004:"OAMDATA",
      0x2005:"PPUSCROLL",0x2006:"PPUADDR",0x2007:"PPUDATA",0x4014:"OAMDMA",0x4015:"APU_STATUS",
      0x4016:"JOY1",0x4017:"JOY2_FRAMECTR",0x8000:"MMC3_BANKSEL",0x8001:"MMC3_BANKDATA",
      0xA000:"MMC3_MIRROR",0xA001:"MMC3_PRGRAM",0xC000:"MMC3_IRQLATCH",0xC001:"MMC3_IRQRELOAD",
      0xE000:"MMC3_IRQOFF",0xE001:"MMC3_IRQON"}
for i in range(0x4000, 0x4014): HW.setdefault(i, "APU_%04X" % i)

def load(rom):
    d = open(rom, "rb").read()
    prg = d[16:16 + d[4] * 16384]
    return [prg[i*8192:(i+1)*8192] for i in range(len(prg)//8192)]

def disasm(banks, bank, base, entries, labels=None):
    mem = banks[bank]
    inr = lambda a: base <= a < base + 8192
    rd = lambda a: mem[a - base]
    code, todo, xrefs, calls_out = {}, list(entries), {}, set()
    global tables, tabend
    tables, tabend = {}, {}
    while todo:
        pc = todo.pop()
        while inr(pc) and pc not in code:
            o = rd(pc)
            if o not in OPS:
                code[pc] = (1, ".db $%02X ; ??? invalid opcode" % o, None); break
            mn, mode = OPS[o]; n = LEN[mode]
            if not inr(pc + n - 1): break
            arg = rd(pc+1) if n == 2 else (rd(pc+1) | rd(pc+2) << 8) if n == 3 else None
            tgt = None
            if mode == "rel":
                tgt = (pc + 2 + (arg - 256 if arg > 127 else arg)) & 0xFFFF
            elif mn in ("JSR", "JMP") and mode == "abs":
                tgt = arg
            code[pc] = (n, (mn, mode, arg), tgt)
            if tgt is not None:
                xrefs.setdefault(tgt, set()).add(pc)
                if inr(tgt): todo.append(tgt)
                else: calls_out.add(tgt)
            if mn == "JSR" and arg in DISPATCH:
                # inline word table follows: A-indexed jump table, never returns
                p = pc + 3; limit = base + 8192
                while p + 1 < limit and p < limit:
                    w = rd(p) | rd(p + 1) << 8
                    if not (0x8000 <= w <= 0xFFFF): break
                    tables.setdefault(pc, []).append(w)
                    xrefs.setdefault(w, set()).add(p)
                    if inr(w):
                        todo.append(w)
                        if w > pc and w < limit: limit = w
                    else: calls_out.add(w)
                    p += 2
                code[pc] = (n, (mn, mode, arg), tgt)
                tabend[pc] = p
                break
            if mn in ("RTS", "RTI", "BRK") or (mn == "JMP"): break
            pc += n
    return code, xrefs, calls_out

def fmt(pc, ins, labels):
    if isinstance(ins, str): return ins
    mn, mode, arg = ins
    def nm(a, w=4):
        if a in labels: return labels[a]
        if a in HW: return HW[a]
        return ("$%04X" if w == 4 else "$%02X") % a
    s = {"imp": "", "acc": "A", "imm": "#$%02X" % (arg or 0),
         "zp": nm(arg, 2) if arg is not None else "", "zpx": "%s,X" % nm(arg, 2) if arg is not None else "",
         "zpy": "%s,Y" % nm(arg, 2) if arg is not None else "",
         "izx": "(%s,X)" % nm(arg, 2) if arg is not None else "", "izy": "(%s),Y" % nm(arg, 2) if arg is not None else "",
         "rel": "", "abs": nm(arg) if arg is not None else "", "abx": "%s,X" % nm(arg) if arg is not None else "",
         "aby": "%s,Y" % nm(arg) if arg is not None else "", "ind": "(%s)" % nm(arg) if arg is not None else ""}[mode]
    return (mn + " " + s).strip()

if __name__ == "__main__":
    rom, bank, base = sys.argv[1], int(sys.argv[2]), int(sys.argv[3], 16)
    banks = load(rom)
    entries = [int(x, 16) for x in sys.argv[4:]]
    code, xrefs, out = disasm(banks, bank, base, entries)
    labels = {}
    for t, srcs in xrefs.items():
        isjsr = any(code.get(s, (0, ("", "", 0)))[1][0] == "JSR" for s in srcs if not isinstance(code.get(s, (0, ""))[1], str))
        labels[t] = ("sub_%04X" if isjsr else "L%04X") % t
    for e in entries: labels.setdefault(e, "entry_%04X" % e)
    mem = banks[bank]
    for pc in sorted(code):
        n, ins, tgt = code[pc]
        if pc in labels:
            refs = sorted(xrefs.get(pc, []))
            print("\n%s:%s" % (labels[pc], ("  ; xrefs " + " ".join("%04X" % r for r in refs[:8])) if refs else ""))
        txt = fmt(pc, ins, labels)
        if tgt is not None: txt = txt.split()[0] + " " + labels.get(tgt, "$%04X" % tgt)
        raw = " ".join("%02X" % mem[pc - base + i] for i in range(n))
        print("  %04X  %-9s %s" % (pc, raw, txt))
        if pc in tables:
            for k, w in enumerate(tables[pc]):
                print("  %04X  .dw %s   ; case %d" % (pc + 3 + 2*k, labels.get(w, "$%04X" % w), k))
    sys.stderr.write("bank %d: %d instructions, %d code bytes, external targets: %s\n" % (
        bank, len(code), sum(v[0] for v in code.values()), " ".join("%04X" % t for t in sorted(out))))

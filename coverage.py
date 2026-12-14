"""Coverage runs: interpreter vs recompiled core over every area and the special game states.

Usage: python -I coverage.py ROM [FRAMES=3000] [--shots]

For each scenario both cores run with the same inputs and RAM pokes; RAM at every idle checkpoint
(see build.py) must be identical. Untraced code that falls back to the interpreter is collected.
Scenarios:
  area_XX   new game -> world map -> Fern Island; the start node's grid cell ($03F8) is poked to
            area XX before the stage is entered, then the player runs right and jumps, pauses
            now and then, and keeps playing through deaths / continues.
  state_*   jump to a game state by poking $70/$71 during the first stage (ending, staff roll,
            warp room, secret room, debug world/scene select, test mode, death).
"""
import os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = ".exe" if os.name == "nt" else ""

def inputs(frames):
    ev = {620: "S", 624: "-", 710: "S", 714: "-", 800: "S", 804: "-", 890: "S", 894: "-"}
    f = 950
    while f < frames:
        ev[f] = "R"; ev[f + 30] = "RA"; ev[f + 44] = "R"
        f += 60
    for p in range(1600, frames, 400):        # pause/unpause, also answers continue screens
        ev[p] = "S"; ev[p + 4] = "-"; ev[p + 40] = "S"; ev[p + 44] = "R"
    return "\n".join("%d %s" % (k, ev[k]) for k in sorted(ev)) + "\n"

BOSSES = {"area_%02X" % a for a in range(0x50, 0x58)}

def attack_inputs(frames):
    """like inputs(), plus a hammer throw (B) every 20 frames"""
    ev = {620: "S", 624: "-", 710: "S", 714: "-", 800: "S", 804: "-", 890: "S", 894: "-"}
    f = 950
    while f < frames:
        for dt, buttons in ((0, "R"), (10, "RB"), (14, "R"), (30, "RA"), (44, "R"), (50, "RB"), (54, "R")):
            ev[f + dt] = buttons
        f += 60
    return "\n".join("%d %s" % (k, ev[k]) for k in sorted(ev)) + "\n"

def scenarios(frames):
    out = []
    for a in range(0x58):
        out.append(("area_%02X" % a, ["-p", "760-800:3F8=%X" % a]))
    for name, st, sub in (("state_ending", 4, 0), ("state_staffroll", 5, 0), ("state_warproom", 6, 0),
                          ("state_secretroom", 7, 0), ("state_worldselect", 11, 0x0A), ("state_sceneselect", 11, 0),
                          ("state_testmode", 12, 0), ("state_death", 2, 8)):
        out.append((name, ["-p", "1000-1000:70=%X" % st, "-p", "1000-1000:71=%X" % sub]))
    for a in (0x00, 0x05, 0x10, 0x21, 0x30, 0x3A, 0x50, 0x53):  # attacking with the stone hammer
        out.append(("attack_%02X" % a, ["-p", "760-800:3F8=%X" % a, "-p", "900-99999:7D5=1"]))
    out.append(("idle_gameover", ["-p", "0-0:0=0"]))     # no movement after entering: energy runs out
    # objects the scripted runs rarely meet, created directly in slot 15 during area 0
    base = ["-p", "760-800:3F8=0"] + sum((["-p", "1000-1000:%s" % p] for p in
            ("5AF=0", "58F=0", "61F=A0", "62F=80", "6AF=0", "6DF=FE", "6FF=0", "63F=9F", "71F=0")), [])
    for name, typ, hit, extra in (("object_25_y_minus", 0x25, 0, []), ("object_26_y_plus", 0x26, 0, []),
                                  ("boss_5B_hit_script", 0x5B, 1, []), ("object_23", 0x23, 0, []),
                                  ("object_23_with_rider", 0x23, 0, ["-p", "1000-1400:670=F"]),
                                  ("object_16_float_away", 0x16, 0, []), ("object_62_path", 0x62, 0, []),
                                  # big hit box (half width $60, height $A0) so the path object touches the player
                                  ("object_62_path_contact", 0x62, 0, ["-p", "1000-9999:6BF=60", "-p", "1000-9999:6CF=A0"])):
        args = base + ["-p", "1000-1000:64F=%X" % typ, "-p", "1000-1000:69F=%X" % typ,
                       "-p", "1000-1000:5BF=%X" % hit, "-p", "1000-1000:60F=3"] + extra
        if name == "object_62_path_contact":    # created at frame 1200: its path then crosses the player
            args = [a.replace("1000-1000:", "1200-1200:").replace("1000-9999:", "1200-9999:") for a in args]
        out.append((name, args))
    return out

def run(rom, frames, name, extra, inp, shots):
    res = []
    for core in ("headless", "headless_recomp"):
        log = os.path.join(HERE, "out", "cov", "%s_%s_fallback.txt" % (name, core))
        args = [os.path.join(HERE, "build", core + EXE), rom, str(frames), "-n", "-h", "-i", inp] + extra
        if shots and core == "headless_recomp":
            args += ["-s", str(frames - 1), "-o", os.path.join(HERE, "out", "cov")]
        r = subprocess.run(args, capture_output=True, text=True, env=dict(os.environ, FALLBACK_LOG=log))
        res.append(r.stdout)
    frame_lines = [l for l in res[1].splitlines() if not l.startswith("nmi")]
    last = frame_lines[-1] if frame_lines else ""
    chk = [[l for l in r.splitlines() if l.startswith("nmi")] for r in res]
    same = chk[0] == chk[1]
    first_diff = None
    if not same:
        a, b = chk
        first_diff = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
    log = os.path.join(HERE, "out", "cov", "%s_headless_recomp_fallback.txt" % name)
    fb = open(log).read().split("\n") if os.path.exists(log) else []
    states = sorted({l.split()[3] for l in frame_lines if len(l.split()) > 3})
    return name, same, first_diff, [x for x in fb if x], last, states

def main():
    rom = os.path.abspath(sys.argv[1])
    frames = int(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2].isdigit() else 3000
    shots = "--shots" in sys.argv
    os.makedirs(os.path.join(HERE, "out", "cov"), exist_ok=True)
    inp = os.path.join(HERE, "out", "cov", "inputs.txt")
    open(inp, "w").write(inputs(frames))
    atk = os.path.join(HERE, "out", "cov", "inputs_attack.txt")
    open(atk, "w").write(attack_inputs(frames * 2))
    idle = os.path.join(HERE, "out", "cov", "inputs_idle.txt")
    open(idle, "w").write("620 S\n624 -\n710 S\n714 -\n800 S\n804 -\n890 S\n894 -\n")
    def job(j):
        name, extra = j
        # boss fights (areas $50-$57) run twice as long: some boss-only script opcodes appear late
        length = frames * (3 if name == "idle_gameover" else 2 if name in BOSSES else 1)
        script = idle if name == "idle_gameover" else atk if name.startswith("attack_") else inp
        return run(rom, length, name, extra, script, shots)
    with ThreadPoolExecutor(max_workers=os.cpu_count()) as ex:
        results = list(ex.map(job, scenarios(frames)))
    all_states, fallbacks, bad = set(), set(), 0
    for name, same, diff, fb, last, states in results:
        all_states |= set(states)
        fallbacks |= set(fb)
        if not same: bad += 1
        verdict = "identical" if same else "DIFF@%d" % diff
        print("%-20s %-10s %s" % (name, verdict, last[last.find("st="):] if last else ""))
    print("\nscenarios: %d, mismatching: %d" % (len(results), bad))
    print("game states visited ($70/$71): %d distinct" % len(all_states))
    print("instructions that fell back to the interpreter: %d distinct PCs" % len(fallbacks))
    for f in sorted(fallbacks)[:40]: print("   ", f)
    sys.exit(1 if bad else 0)

if __name__ == "__main__":
    main()

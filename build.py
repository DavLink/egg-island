"""Build the port with zig cc.

Usage: python -I build.py ROM [--zig PATH] [--verify] [--get-sdl]
       python -I build.py --release [--version X.Y.Z] [--zig PATH]

Normal build (needs your ROM): regenerates the recompiled C from it (gen/) and compiles
  build/EggIsland-NoMenu.exe  Windows front end (Win32 API only), no launcher
  build/EggIsland(.exe)       portable SDL2 front end (gamepad, key config, fullscreen); on Windows the SDL2
                             MinGW dev package is used from third_party (--get-sdl downloads it from the
                             official libsdl-org GitHub release), elsewhere `sdl2-config` must be available
  build/headless.exe         reference interpreter core (no window)
  build/headless_recomp.exe  recompiled core (no window)
  --verify                   runs both headless cores for 3600 frames of scripted play + 8000 frames of attract
                             demo and compares RAM at every idle checkpoint (each NMI that interrupts the main
                             idle loop, i.e. after the frame's work is done; dead stack excluded, idle-loop return
                             frames canonicalized) and checks that nothing falls back to the interpreter.

Release build (no ROM involved): --release builds dist/EggIsland-X.Y.Z-windows-x64.zip. Its front ends run the
game's code from the player's ROM with the interpreter, so the executables contain no game code at all.
"""
import glob, os, shutil, subprocess, sys, urllib.request, zipfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = ".exe" if os.name == "nt" else ""
SDL_VERSION = "2.32.10"

# ---- what goes into each program ---------------------------------------------------------------------
CORE = ["cpu.c", "nes.c", "apu.c", "widescreen.c", "ws_hooks.c", "gen/ws_table.c"]   # in every program
CFLAGS = ["-O2", "-Wall", "-Wno-unused-parameter"]
WIN_TARGET = ["-target", "x86_64-windows-gnu"]
WIN32_LIBS = ["-lgdi32", "-luser32", "-lwinmm", "-lcomdlg32", "-Wl,--subsystem,windows"]

def recomp_objs(banks):
    """the recompiled core: generated code, the oracle, and the optional hand-written routines"""
    hand = ["handwritten.c"] if os.path.exists(os.path.join(HERE, "handwritten.c")) else []
    return ["gen/recomp.c", "oracle.c"] + hand + ["build/obj/r%s.o" % b for b in banks]

def sdl_root():
    roots = glob.glob(os.path.join(HERE, "third_party", "SDL2-*", "x86_64-w64-mingw32"))
    return roots[0] if roots else None

def sdl_args(root):
    """compile and link arguments for the SDL2 MinGW package"""
    return (["-I" + os.path.join(root, "include", "SDL2"), "-Dmain=SDL_main"],
            [os.path.join(root, "lib", "libSDL2main.a"), os.path.join(root, "lib", "libSDL2.dll.a"),
             "-lshell32", "-lcomdlg32", "-lgdi32", "-Wl,--subsystem,windows"])

# ---- tools ---------------------------------------------------------------------------------------------
def find_zig(arg):
    if arg: return arg
    z = shutil.which("zig")
    if z: return z
    base = os.path.expandvars(r"%LOCALAPPDATA%\Microsoft\WinGet\Packages")
    if os.path.isdir(base):
        for d in os.listdir(base):
            if d.startswith("zig.zig"):
                for root, _, files in os.walk(os.path.join(base, d)):
                    if "zig.exe" in files: return os.path.join(root, "zig.exe")
    sys.exit("zig not found: install it (winget install zig.zig) or pass --zig")

def run(cmd, **kw):
    r = subprocess.run(cmd, cwd=HERE, **kw)
    if r.returncode: sys.exit("failed: %s" % " ".join(cmd))
    return r

def get_sdl():
    dest = os.path.join(HERE, "third_party")
    if glob.glob(os.path.join(dest, "SDL2-*")): return
    os.makedirs(dest, exist_ok=True)
    url = ("https://github.com/libsdl-org/SDL/releases/download/release-%s/SDL2-devel-%s-mingw.zip"
           % (SDL_VERSION, SDL_VERSION))
    zpath = os.path.join(dest, "sdl2.zip")
    print("downloading", url)
    urllib.request.urlretrieve(url, zpath)
    zipfile.ZipFile(zpath).extractall(dest)

# ---- widescreen patch table ----------------------------------------------------------------------------
KINDS = {"hook": "WS_HOOK", "wshook": "WS_WSHOOK", "wsjump": "WS_WSJUMP", "imm": "WS_IMM",
         "optjump": "WS_OPTJUMP", "optimm": "WS_OPTIMM"}

def gen_ws_table():
    """gen/ws_table.c: the patches of ws_patches.txt for the interpreter (port data only, no ROM needed)"""
    os.makedirs(os.path.join(HERE, "gen"), exist_ok=True)
    decl, funcs, rows = [], [], []
    for line in open(os.path.join(HERE, "ws_patches.txt")):
        f = line.split("#", 1)[0].split(None, 3)
        if not f: continue
        kind, bank, addr, rest = f[0], int(f[1], 16), int(f[2], 16), f[3].strip()
        if kind in ("imm", "optimm"):
            fn = "ws_imm_%X_%04X" % (bank, addr)
            funcs.append("static uint8_t %s(NES *n) { (void)n; return (uint8_t)(%s); }" % (fn, rest))
        else:
            fn = rest
            decl.append("%s %s(NES *n);" % ("uint16_t" if kind in ("wsjump", "optjump") else "void", fn))
        rows.append("    { 0x%X, %s, 0x%04X, (void (*)(void))%s }," % (bank, KINDS[kind], addr, fn))
    out = ["/* GENERATED by build.py from ws_patches.txt (no ROM data) - do not edit */", '#include "../nes.h"',
           "extern int ws_spawn_extra, ws_spawn_cur;", "extern int opt_inf_energy, opt_inf_lives, opt_big_inventory, opt_start_items, opt_all_stages;"]
    out += decl + funcs
    out += ["const WsPatch ws_patches[] = {"] + rows + ["};", "const int ws_patch_count = %d;" % len(rows)]
    open(os.path.join(HERE, "gen", "ws_table.c"), "w").write("\n".join(out) + "\n")

# ---- normal build --------------------------------------------------------------------------------------
def recompile(zig, rom):
    """ROM -> gen/recomp*.c -> build/obj/r<bank>.o; returns the bank list"""
    os.makedirs(os.path.join(HERE, "build", "obj"), exist_ok=True)
    run([sys.executable, "-I", "recomp.py", rom, os.path.join("gen", "recomp.c")])
    gen = os.path.join(HERE, "gen")
    banks = sorted(f[len("recomp_bank"):-2] for f in os.listdir(gen) if f.startswith("recomp_bank"))
    with ThreadPoolExecutor() as ex:
        list(ex.map(lambda b: run([zig, "cc", "-O1", "-c", "-Wno-unused-label", "gen/recomp_bank%s.c" % b,
                                   "-o", "build/obj/r%s.o" % b]), banks))
    return banks

def build_sdl(zig, objs):
    srcs = ["play_sdl.c", "menu.c"] + CORE + objs
    if os.name == "nt":
        root = sdl_root()
        if not root: return False
        cflags, libs = sdl_args(root)
        run([zig, "cc", "-DRECOMP"] + CFLAGS + WIN_TARGET + cflags + srcs + libs + ["-o", "build/EggIsland.exe"])
        shutil.copy(os.path.join(root, "bin", "SDL2.dll"), os.path.join(HERE, "build", "SDL2.dll"))
        return True
    cfg = shutil.which("sdl2-config")
    if not cfg: return False
    flags = subprocess.run([cfg, "--cflags", "--libs"], capture_output=True, text=True).stdout.split()
    run([zig, "cc", "-DRECOMP"] + CFLAGS + srcs + flags + ["-o", "build/EggIsland"])
    return True

def build(zig, rom, args):
    gen_ws_table()
    banks = recompile(zig, rom)
    objs = recomp_objs(banks)
    run([zig, "cc"] + CFLAGS + CORE + ["headless.c", "-o", "build/headless" + EXE])
    run([zig, "cc", "-DRECOMP"] + CFLAGS + CORE + ["headless.c"] + objs + ["-o", "build/headless_recomp" + EXE])
    built = ["build/headless" + EXE, "build/headless_recomp" + EXE]
    if os.name == "nt":
        run([zig, "cc", "-DRECOMP"] + CFLAGS + WIN_TARGET + ["play_win32.c"] + CORE + objs + WIN32_LIBS
            + ["-o", "build/EggIsland-NoMenu.exe"])
        built.append("build/EggIsland-NoMenu.exe")
    if "--get-sdl" in args and os.name == "nt": get_sdl()
    if build_sdl(zig, objs): built.append("build/EggIsland" + EXE)
    else: built.append("(SDL front end skipped: no SDL2)")
    print("built " + ", ".join(built))

# ---- release build -------------------------------------------------------------------------------------
def release(zig, version):
    """Windows release without game code: interpreter front ends, no recompiled code, no ROM involved."""
    gen_ws_table()
    get_sdl()
    root = sdl_root()
    if not root: sys.exit("SDL2 development package missing")
    out = os.path.join(HERE, "dist", "EggIsland")
    if os.path.isdir(out): shutil.rmtree(out)
    os.makedirs(out)
    for src in CORE:                                  # guard: nothing generated from a ROM may be linked
        if "recomp" in src or src == "handwritten.c": sys.exit("release must not link %s" % src)
    flags = CFLAGS + WIN_TARGET + ["-s"]
    run([zig, "cc"] + flags + ["play_win32.c"] + CORE + WIN32_LIBS + ["-o", os.path.join(out, "EggIsland-NoMenu.exe")])
    cflags, libs = sdl_args(root)
    run([zig, "cc"] + flags + cflags + ["-DEGG_VERSION=\"%s\"" % version, "play_sdl.c", "menu.c"] + CORE + libs
        + ["-o", os.path.join(out, "EggIsland.exe")])
    for junk in glob.glob(os.path.join(out, "*.pdb")) + glob.glob(os.path.join(out, "*.lib")): os.remove(junk)

    shutil.copy(os.path.join(root, "bin", "SDL2.dll"), out)
    lic = glob.glob(os.path.join(os.path.dirname(root), "LICENSE.txt")) + \
          glob.glob(os.path.join(os.path.dirname(root), "COPYING.txt"))
    if lic: shutil.copy(lic[0], os.path.join(out, "SDL2-LICENSE.txt"))
    shutil.copy(os.path.join(HERE, "egg_island.cfg.example"), out)
    for name, dst in (("LICENSE", "LICENSE.txt"), ("release_readme.txt", "README.txt")):
        src = os.path.join(HERE, name)
        if not os.path.exists(src): src = os.path.join(HERE, "public", name)
        text = open(src, encoding="utf-8").read().replace("{VERSION}", version)
        open(os.path.join(out, dst), "w", encoding="utf-8", newline="\r\n").write(text)

    zpath = os.path.join(HERE, "dist", "EggIsland-%s-windows-x64.zip" % version)
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for name in sorted(os.listdir(out)):
            z.write(os.path.join(out, name), "EggIsland/" + name)
    for name in sorted(os.listdir(out)):
        print("  %-26s %9d bytes" % (name, os.path.getsize(os.path.join(out, name))))
    print("release:", zpath)

# ---- verification --------------------------------------------------------------------------------------
def verify(rom):
    os.makedirs(os.path.join(HERE, "out"), exist_ok=True)
    script = os.path.join(HERE, "out", "verify_inputs.txt")
    lines = []
    for f in range(620, 2400, 90): lines += ["%d S" % f, "%d -" % (f + 4)]
    lines += ["2400 R", "3400 RA", "3420 R"]
    open(script, "w").write("\n".join(lines) + "\n")
    ok = True
    for frames, extra in ((3600, ["-i", script]), (8000, [])):
        outs = []
        for name in ("headless", "headless_recomp"):
            env = dict(os.environ, FALLBACK_LOG=os.path.join(HERE, "out", "fallback.txt"))
            r = subprocess.run([os.path.join(HERE, "build", name + EXE), rom, str(frames), "-n"] + extra,
                               cwd=HERE, capture_output=True, text=True, env=env)
            outs.append(r.stdout); print(r.stderr.strip())
        same = outs[0] == outs[1]
        fb = open(os.path.join(HERE, "out", "fallback.txt")).read().strip()
        print("%d frames: RAM %s at all %d idle checkpoints, fallbacks: %s"
              % (frames, "IDENTICAL" if same else "DIFFERENT", outs[0].count("nmi "), fb or "none"))
        ok &= same
    sys.exit(0 if ok else 1)

def main():
    args = sys.argv[1:]
    if not args: sys.exit(__doc__)
    zig = find_zig(args[args.index("--zig") + 1] if "--zig" in args else None)
    if "--release" in args:
        release(zig, args[args.index("--version") + 1] if "--version" in args else "0.0.0")
        return
    rom = os.path.abspath(args[0])
    build(zig, rom, args)
    if "--verify" in args: verify(rom)

if __name__ == "__main__":
    main()

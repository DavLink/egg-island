"""Build the port: regenerate the recompiled C from your ROM and compile both runners with zig cc.

Usage: python -I port/build.py ROM [--zig PATH] [--verify] [--get-sdl]

  build/egg_island.exe       Windows front end (Win32 API only)
  build/egg_island_sdl(.exe) portable SDL2 front end (gamepad, key config, fullscreen); on Windows the SDL2
                             MinGW dev package is used from port/third_party (--get-sdl downloads it from the
                             official libsdl-org GitHub release), elsewhere `sdl2-config` must be available

  build/headless.exe         reference interpreter core
  build/headless_recomp.exe  recompiled core (generated from the ROM into port/gen/)
  --verify                   runs both for 3600 frames of scripted play + 8000 frames of attract demo and
                             compares RAM at every idle checkpoint (each NMI that interrupts the main idle
                             loop, i.e. after the frame's work is done; dead stack excluded, idle-loop
                             return frames canonicalized) and checks that nothing falls back. Frame-exact
                             comparison is not used because hand-written routines run atomically, so a
                             frame boundary can fall "inside" them in the interpreter but not in the port.
"""
import glob, os, shutil, subprocess, sys, urllib.request, zipfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))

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

def port_objs():
    """C files of the recompiled core besides gen/: hand-written replacements are optional"""
    extra = ["handwritten.c"] if os.path.exists(os.path.join(HERE, "handwritten.c")) else []
    return ["gen/recomp.c", "ws_hooks.c", "oracle.c"] + extra

def main():
    args = sys.argv[1:]
    if not args: sys.exit(__doc__)
    rom = os.path.abspath(args[0])
    zig = find_zig(args[args.index("--zig") + 1] if "--zig" in args else None)
    exe = ".exe" if os.name == "nt" else ""
    os.makedirs(os.path.join(HERE, "build", "obj"), exist_ok=True)
    run([sys.executable, "-I", "recomp.py", rom, os.path.join("gen", "recomp.c")])
    banks = sorted(f[len("recomp_bank"):-2] for f in os.listdir(os.path.join(HERE, "gen")) if f.startswith("recomp_bank"))
    with ThreadPoolExecutor() as ex:
        list(ex.map(lambda b: run([zig, "cc", "-O1", "-c", "-Wno-unused-label", "gen/recomp_bank%s.c" % b,
                                   "-o", "build/obj/r%s.o" % b]), banks))
    common = ["-O2", "-Wall", "-Wno-unused-parameter", "cpu.c", "nes.c", "apu.c", "widescreen.c", "headless.c"]
    run([zig, "cc"] + common + ["-o", "build/headless" + exe])
    run([zig, "cc", "-DRECOMP"] + common + port_objs() + ["build/obj/r%s.o" % b for b in banks]
        + ["-o", "build/headless_recomp" + exe])
    if os.name == "nt":
        run([zig, "cc", "-O2", "-DRECOMP", "-Wall", "-Wno-unused-parameter", "-target", "x86_64-windows-gnu",
             "play_win32.c", "cpu.c", "nes.c", "apu.c", "widescreen.c"] + port_objs()
            + ["build/obj/r%s.o" % b for b in banks]
            + ["-lgdi32", "-luser32", "-lwinmm", "-lcomdlg32", "-Wl,--subsystem,windows", "-o", "build/egg_island.exe"])
    if "--get-sdl" in args and os.name == "nt": get_sdl()
    built_sdl = build_sdl(zig, exe, banks)
    print("built build/headless%s, build/headless_recomp%s%s%s" % (exe, exe, ", build/egg_island.exe" if os.name == "nt" else "",
                                                             ", build/egg_island_sdl" + exe if built_sdl else " (SDL front end skipped: no SDL2)"))
    if "--verify" in args:
        verify(rom, exe)

SDL_VERSION = "2.32.10"

def get_sdl():
    dest = os.path.join(HERE, "third_party")
    if glob.glob(os.path.join(dest, "SDL2-*")): return
    os.makedirs(dest, exist_ok=True)
    url = "https://github.com/libsdl-org/SDL/releases/download/release-%s/SDL2-devel-%s-mingw.zip" % (SDL_VERSION, SDL_VERSION)
    zpath = os.path.join(dest, "sdl2.zip")
    print("downloading", url)
    urllib.request.urlretrieve(url, zpath)
    zipfile.ZipFile(zpath).extractall(dest)

def build_sdl(zig, exe, banks):
    objs = port_objs() + ["build/obj/r%s.o" % b for b in banks]
    srcs = ["play_sdl.c", "cpu.c", "nes.c", "apu.c", "widescreen.c"] + objs
    if os.name == "nt":
        roots = glob.glob(os.path.join(HERE, "third_party", "SDL2-*", "x86_64-w64-mingw32"))
        if not roots: return False
        s = roots[0]
        run([zig, "cc", "-O2", "-DRECOMP", "-Wall", "-Wno-unused-parameter", "-target", "x86_64-windows-gnu",
             "-I" + os.path.join(s, "include", "SDL2"), "-Dmain=SDL_main"] + srcs
            + [os.path.join(s, "lib", "libSDL2main.a"), os.path.join(s, "lib", "libSDL2.dll.a"), "-lshell32",
               "-Wl,--subsystem,windows", "-o", "build/egg_island_sdl.exe"])
        shutil.copy(os.path.join(s, "bin", "SDL2.dll"), os.path.join(HERE, "build", "SDL2.dll"))
        return True
    cfg = shutil.which("sdl2-config")
    if not cfg: return False
    flags = subprocess.run([cfg, "--cflags", "--libs"], capture_output=True, text=True).stdout.split()
    run([zig, "cc", "-O2", "-DRECOMP", "-Wall", "-Wno-unused-parameter"] + srcs + flags + ["-o", "build/egg_island_sdl"])
    return True

def verify(rom, exe):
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
            r = subprocess.run([os.path.join(HERE, "build", name + exe), rom, str(frames), "-n"] + extra,
                               cwd=HERE, capture_output=True, text=True, env=env)
            outs.append(r.stdout); print(r.stderr.strip())
        same = outs[0] == outs[1]
        fb = open(os.path.join(HERE, "out", "fallback.txt")).read().strip()
        print("%d frames: RAM %s at all %d idle checkpoints, fallbacks: %s"
              % (frames, "IDENTICAL" if same else "DIFFERENT", outs[0].count("nmi "), fb or "none"))
        ok &= same
    sys.exit(0 if ok else 1)

if __name__ == "__main__":
    main()

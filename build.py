"""Build the port with zig cc.

Usage: python -I build.py ROM [--zig PATH] [--verify] [--get-sdl]
       python -I build.py --release [--version X.Y.Z] [--zig PATH]
       python3 -I build.py --release --linux [--version X.Y.Z] [--cc CC] [--sdl-prefix DIR]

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
--release --linux builds the same front end for Linux: dist/EggIsland-X.Y.Z-linux-x64.tar.gz and, if appimagetool
is on the PATH, dist/EggIsland-X.Y.Z-linux-x64.AppImage. SDL2 is linked statically from --sdl-prefix (its
sdl2-config); the compiler is zig if found, else --cc or $CC or cc. linux/build_release.sh runs it in an old
Ubuntu container so the binary runs on any distro with glibc 2.27 or newer.
--release --mac (on macOS, clang) builds dist/EggIsland-X.Y.Z-macos.zip: EggIsland.app, universal (arm64 + x86_64),
ad-hoc signed, SDL2 linked statically from --sdl-prefix. mac/build_release.sh builds that SDL2 and runs it.

Outside Windows the launcher's text needs fonts (Windows uses GDI): both builds download stb_truetype, Noto Sans and
DejaVu Sans (for the arrows Noto lacks) into third_party/ and embed them (gen/font_data.c). Without them the SDL
front end starts the game directly, with no launcher.

The launcher's pictures (assets/*.png: background, egg, wordmark) are embedded on every platform (gen/image_data.c)
and decoded with stb_image, downloaded into third_party/stb/. Without it the launcher draws its plain shapes instead.
"""
import glob, os, shutil, subprocess, sys, tarfile, urllib.request, zipfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = ".exe" if os.name == "nt" else ""
SDL_VERSION = "2.32.10"
STB_COMMIT = "21866938dc8288aec83f31bb02e655a0d3847cd7"
NOTO_URL = "https://github.com/notofonts/notofonts.github.io/raw/main/fonts/NotoSans/hinted/ttf/"
NOTO_LICENSE = "https://raw.githubusercontent.com/notofonts/latin-greek-cyrillic/main/OFL.txt"
DEJAVU_URL = ("https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/"
              "dejavu-fonts-ttf-2.37.tar.bz2")

# ---- what goes into each program ---------------------------------------------------------------------
CORE = ["cpu.c", "nes.c", "apu.c", "widescreen.c", "ws_hooks.c", "rewind.c", "savefile.c", "gen/ws_table.c"]   # in every program
CFLAGS = ["-O2", "-Wall", "-Wno-unused-parameter"]
WIN_TARGET = ["-target", "x86_64-windows-gnu"]
WIN_ICON = ["egg.rc"]                                  # the egg logo as the .exe icon (zig compiles .rc files)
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

# ---- fonts for the menu outside Windows -----------------------------------------------------------------
FONT_DIR = os.path.join(HERE, "third_party", "fonts")
FONTS = (("egg_font_regular", "NotoSans-Regular.ttf"), ("egg_font_bold", "NotoSans-Bold.ttf"),
         ("egg_font_fallback", "DejaVuSans.ttf"))

def download(url, path):
    if os.path.exists(path): return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    print("downloading", url)
    urllib.request.urlretrieve(url, path + ".part")
    os.replace(path + ".part", path)

def get_fonts():
    """stb_truetype.h, the fonts and their licenses into third_party/ (never committed)"""
    download("https://raw.githubusercontent.com/nothings/stb/%s/stb_truetype.h" % STB_COMMIT,
             os.path.join(HERE, "third_party", "stb", "stb_truetype.h"))
    for name in ("NotoSans-Regular.ttf", "NotoSans-Bold.ttf"):
        download(NOTO_URL + name, os.path.join(FONT_DIR, name))
    download(NOTO_LICENSE, os.path.join(FONT_DIR, "NotoSans-OFL.txt"))
    if not os.path.exists(os.path.join(FONT_DIR, "DejaVuSans.ttf")):
        tpath = os.path.join(FONT_DIR, "dejavu.tar.bz2")
        download(DEJAVU_URL, tpath)
        with tarfile.open(tpath) as t:
            for m in t.getmembers():
                base = os.path.basename(m.name)
                if base in ("DejaVuSans.ttf", "LICENSE"):
                    data = t.extractfile(m).read()
                    out = "DejaVuSans.ttf" if base.endswith(".ttf") else "DejaVu-LICENSE.txt"
                    open(os.path.join(FONT_DIR, out), "wb").write(data)
        os.remove(tpath)

IMAGES = (("egg_img_bg", "background.png"), ("egg_img_egg", "egg.png"), ("egg_img_word", "wordmark.png"))

MACHO = False                                          # set by the macOS release: Mach-O assembler syntax

def asm_syntax(line, syms):
    """an ELF __asm__ embedding line in Mach-O syntax when building for macOS (section names, _ on C symbols)"""
    if not MACHO: return line
    line = line.replace(".section .rodata\\n.balign 16", ".section __TEXT,__const\\n.p2align 4")
    line = line.replace(".previous", ".text")
    for s in syms:
        line = line.replace(".globl %s\\n" % s, ".globl _%s\\n" % s).replace("\\n%s:" % s, "\\n_%s:" % s)
    return line

def get_stb_image():
    download("https://raw.githubusercontent.com/nothings/stb/%s/stb_image.h" % STB_COMMIT,
             os.path.join(HERE, "third_party", "stb", "stb_image.h"))

def image_args():
    """compile arguments and sources that embed the launcher's pictures ([] if stb_image or a picture is missing)"""
    if not os.path.exists(os.path.join(HERE, "third_party", "stb", "stb_image.h")): return []
    if not all(os.path.exists(os.path.join(HERE, "assets", f)) for _, f in IMAGES): return []
    os.makedirs(os.path.join(HERE, "gen"), exist_ok=True)
    out = ["/* GENERATED by build.py: the launcher pictures (assets/), included by the assembler */"]
    for sym, f in IMAGES:                             # sym .. sym_end is the PNG file
        out.append(asm_syntax('__asm__(".section .rodata\\n.balign 16\\n.globl %s\\n.globl %s_end\\n%s:\\n'
                   '.incbin \\"assets/%s\\"\\n%s_end:\\n.text");' % (sym, sym, sym, f, sym), (sym, sym + "_end")))
    open(os.path.join(HERE, "gen", "image_data.c"), "w").write("\n".join(out) + "\n")
    return ["-DEGG_IMAGES", "-I" + os.path.join(HERE, "third_party", "stb"), "gen/image_data.c"]

def font_args():
    """compile arguments and sources that give the menu its text outside Windows ([] if the fonts are missing)"""
    if not all(os.path.exists(os.path.join(FONT_DIR, f)) for _, f in FONTS): return []
    os.makedirs(os.path.join(HERE, "gen"), exist_ok=True)
    out = ["/* GENERATED by build.py: the menu fonts (third_party/fonts), included by the assembler */"]
    for sym, f in FONTS:                              # path relative to HERE, where the compiler runs
        out.append(asm_syntax('__asm__(".section .rodata\\n.balign 16\\n.globl %s\\n%s:\\n'
                   '.incbin \\"third_party/fonts/%s\\"\\n.byte 0\\n.previous");' % (sym, sym, f), (sym,)))
    open(os.path.join(HERE, "gen", "font_data.c"), "w").write("\n".join(out) + "\n")
    return ["-DEGG_FONTS", "-I" + os.path.join(HERE, "third_party", "stb"), "gen/font_data.c"]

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
    srcs = ["play_sdl.c", "menu.c", "update.c"] + CORE + objs
    if os.name == "nt":
        root = sdl_root()
        if not root: return False
        cflags, libs = sdl_args(root)
        get_stb_image()
        run([zig, "cc", "-DRECOMP"] + CFLAGS + WIN_TARGET + cflags + image_args() + srcs + WIN_ICON + libs + ["-o", "build/EggIsland.exe"])
        shutil.copy(os.path.join(root, "bin", "SDL2.dll"), os.path.join(HERE, "build", "SDL2.dll"))
        return True
    cfg = shutil.which("sdl2-config")
    if not cfg: return False
    flags = subprocess.run([cfg, "--cflags", "--libs"], capture_output=True, text=True).stdout.split()
    get_fonts()
    get_stb_image()
    run([zig, "cc", "-DRECOMP"] + CFLAGS + font_args() + image_args() + srcs + flags + ["-o", "build/EggIsland"])
    return True

def build(zig, rom, args):
    gen_ws_table()
    banks = recompile(zig, rom)
    objs = recomp_objs(banks)
    run([zig, "cc"] + CFLAGS + CORE + ["headless.c", "-o", "build/headless" + EXE])
    run([zig, "cc", "-DRECOMP"] + CFLAGS + CORE + ["headless.c"] + objs + ["-o", "build/headless_recomp" + EXE])
    built = ["build/headless" + EXE, "build/headless_recomp" + EXE]
    if os.name == "nt":
        run([zig, "cc", "-DRECOMP"] + CFLAGS + WIN_TARGET + ["play_win32.c"] + CORE + objs + WIN_ICON + WIN32_LIBS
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
    run([zig, "cc"] + flags + ["play_win32.c"] + CORE + WIN_ICON + WIN32_LIBS + ["-o", os.path.join(out, "EggIsland-NoMenu.exe")])
    cflags, libs = sdl_args(root)
    get_stb_image()
    run([zig, "cc"] + flags + cflags + image_args() + ["-DEGG_VERSION=\"%s\"" % version, "play_sdl.c", "menu.c", "update.c"] + CORE + WIN_ICON + libs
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

# ---- Linux release ------------------------------------------------------------------------------------
def find_cc(args):
    """the C compiler for the Linux release, as a command list"""
    if "--cc" in args: return args[args.index("--cc") + 1].split()
    if os.environ.get("CC"): return os.environ["CC"].split()
    z = shutil.which("zig")
    return [z, "cc"] if z else ["cc"]

def public_file(name):
    src = os.path.join(HERE, name)
    return src if os.path.exists(src) else os.path.join(HERE, "public", name)

def release_linux(cc, version, sdl_prefix):
    """Linux release without game code: the interpreter front end, SDL2 linked in, no ROM involved."""
    gen_ws_table()
    get_fonts()
    get_stb_image()
    cfg = os.path.join(sdl_prefix, "bin", "sdl2-config") if sdl_prefix else shutil.which("sdl2-config")
    if not cfg or not os.path.exists(cfg): sys.exit("sdl2-config not found: pass --sdl-prefix (static SDL2 build)")
    out_of = lambda *a: subprocess.run([cfg] + list(a), stdout=subprocess.PIPE, universal_newlines=True).stdout
    sdl_cflags, sdl_libs = out_of("--cflags").split(), out_of("--static-libs").split()   # (Python 3.6: no text=)
    # link SDL2 itself statically: its X11 / Wayland / audio / gamepad backends are loaded at run time
    sdl_libs = [os.path.join(os.path.dirname(os.path.dirname(cfg)), "lib", "libSDL2.a") if a == "-lSDL2" else a
                for a in sdl_libs if a not in ("-lSDL2main",)]
    for src in CORE:                                  # guard: nothing generated from a ROM may be linked
        if "recomp" in src or src == "handwritten.c": sys.exit("release must not link %s" % src)

    stage = os.path.join(HERE, "dist", "linux")
    if os.path.isdir(stage): shutil.rmtree(stage)
    out = os.path.join(stage, "EggIsland")
    os.makedirs(out)
    exe = os.path.join(out, "EggIsland")
    run(cc + CFLAGS + ["-s", "-DEGG_VERSION=\"%s\"" % version] + sdl_cflags + font_args() + image_args()
        + ["play_sdl.c", "menu.c", "update.c"] + CORE + sdl_libs + ["-static-libgcc", "-lm", "-ldl", "-lpthread", "-lrt",
                                                       "-o", exe])
    licenses = [(os.path.join(HERE, "LICENSE"), "LICENSE.txt"),
                (os.path.join(sdl_prefix or "", "LICENSE.txt"), "SDL2-LICENSE.txt"),
                (os.path.join(FONT_DIR, "NotoSans-OFL.txt"), "NotoSans-LICENSE.txt"),
                (os.path.join(FONT_DIR, "DejaVu-LICENSE.txt"), "DejaVuSans-LICENSE.txt")]
    for src, dst in licenses:
        if not os.path.exists(src): sys.exit("missing license file %s" % src)
        shutil.copy(src, os.path.join(out, dst))
    shutil.copy(os.path.join(HERE, "egg_island.cfg.example"), out)
    text = open(public_file("release_readme_linux.txt"), encoding="utf-8").read().replace("{VERSION}", version)
    open(os.path.join(out, "README.txt"), "w", encoding="utf-8", newline="\n").write(text)

    def norm(ti):                                     # reproducible archive: no owner, fixed modes
        ti.uid = ti.gid = 0; ti.uname = ti.gname = ""
        ti.mode = 0o755 if ti.isdir() or ti.name.endswith("/EggIsland") else 0o644
        return ti
    tpath = os.path.join(HERE, "dist", "EggIsland-%s-linux-x64.tar.gz" % version)
    with tarfile.open(tpath, "w:gz") as t:
        t.add(out, "EggIsland", filter=norm)
    built = [tpath]

    # AppImage: one file; settings go to ~/.local/share/EggIsland/ since the image is read-only
    tool = shutil.which("appimagetool")
    if tool:
        app = os.path.join(stage, "EggIsland.AppDir")
        os.makedirs(os.path.join(app, "usr", "bin"))
        shutil.copy(exe, os.path.join(app, "usr", "bin", "EggIsland"))
        doc = os.path.join(app, "usr", "share", "doc", "egg-island")
        os.makedirs(doc)
        for name in os.listdir(out):
            if name != "EggIsland": shutil.copy(os.path.join(out, name), doc)
        open(os.path.join(app, "AppRun"), "w", newline="\n").write(
            '#!/bin/sh\nHERE="$(dirname "$(readlink -f "$0")")"\nexec "$HERE/usr/bin/EggIsland" "$@"\n')
        os.chmod(os.path.join(app, "AppRun"), 0o755)
        os.chmod(os.path.join(app, "usr", "bin", "EggIsland"), 0o755)
        open(os.path.join(app, "egg-island.desktop"), "w", newline="\n").write(
            "[Desktop Entry]\nType=Application\nName=Egg Island\nComment=PC port of Adventure Island II (NES)\n"
            "Exec=EggIsland %f\nIcon=egg-island\nCategories=Game;\nTerminal=false\n")
        icon = os.path.join(app, "egg-island.png")         # appimagetool wants a PNG for .DirIcon
        if shutil.which("rsvg-convert"):
            run(["rsvg-convert", "-w", "256", "-h", "256", "-o", icon, public_file("egg.svg")])
            os.symlink("egg-island.png", os.path.join(app, ".DirIcon"))
        else: shutil.copy(public_file("egg.svg"), os.path.join(app, "egg-island.svg"))
        apath = os.path.join(HERE, "dist", "EggIsland-%s-linux-x64.AppImage" % version)
        if os.path.exists(apath): os.remove(apath)
        runtime = os.environ.get("APPIMAGE_RUNTIME_FILE")    # else appimagetool downloads the runtime
        run([tool, "--no-appstream"] + (["--runtime-file", runtime] if runtime else []) + [app, apath],
            env=dict(os.environ, ARCH="x86_64"))
        built.append(apath)
    else: print("appimagetool not on the PATH: AppImage skipped")
    for name in sorted(os.listdir(out)):
        print("  %-26s %9d bytes" % (name, os.path.getsize(os.path.join(out, name))))
    for b in built: print("release:", b, os.path.getsize(b), "bytes")

# ---- macOS release ------------------------------------------------------------------------------------
INFO_PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>Egg Island</string>
<key>CFBundleDisplayName</key><string>Egg Island</string>
<key>CFBundleIdentifier</key><string>io.github.eggisland</string>
<key>CFBundleExecutable</key><string>EggIsland</string>
<key>CFBundleIconFile</key><string>egg</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>{VERSION}</string>
<key>CFBundleVersion</key><string>{VERSION}</string>
<key>LSMinimumSystemVersion</key><string>{MINOS}</string>
<key>LSApplicationCategoryType</key><string>public.app-category.games</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
"""
MAC_MINOS = "10.13"

def release_mac(version, sdl_prefix):
    """macOS release without game code: EggIsland.app (arm64 + x86_64), SDL2 linked in, no ROM involved."""
    global MACHO
    MACHO = True
    gen_ws_table()
    get_fonts()
    get_stb_image()
    cfg = os.path.join(sdl_prefix, "bin", "sdl2-config") if sdl_prefix else shutil.which("sdl2-config")
    if not cfg or not os.path.exists(cfg): sys.exit("sdl2-config not found: pass --sdl-prefix (static SDL2 build)")
    out_of = lambda *a: subprocess.run([cfg] + list(a), stdout=subprocess.PIPE, universal_newlines=True).stdout
    sdl_cflags, sdl_libs = out_of("--cflags").split(), out_of("--static-libs").split()
    lib = os.path.join(os.path.dirname(os.path.dirname(cfg)), "lib", "libSDL2.a")
    sdl_libs = [lib if a == "-lSDL2" else a for a in sdl_libs if a not in ("-lSDL2main",)]
    for src in CORE:                                  # guard: nothing generated from a ROM may be linked
        if "recomp" in src or src == "handwritten.c": sys.exit("release must not link %s" % src)

    stage = os.path.join(HERE, "dist", "mac")
    if os.path.isdir(stage): shutil.rmtree(stage)
    app = os.path.join(stage, "EggIsland.app")
    macos, res = os.path.join(app, "Contents", "MacOS"), os.path.join(app, "Contents", "Resources")
    os.makedirs(macos); os.makedirs(res)
    run(["clang", "-arch", "arm64", "-arch", "x86_64", "-mmacosx-version-min=" + MAC_MINOS] + CFLAGS
        + ["-DEGG_VERSION=\"%s\"" % version] + sdl_cflags + font_args() + image_args()
        + ["play_sdl.c", "menu.c", "update.c"] + CORE + sdl_libs + ["-lm", "-o", os.path.join(macos, "EggIsland")])
    run(["strip", "-x", os.path.join(macos, "EggIsland")])
    open(os.path.join(app, "Contents", "Info.plist"), "w", newline="\n").write(
        INFO_PLIST.replace("{VERSION}", version).replace("{MINOS}", MAC_MINOS))
    icns = os.path.join(HERE, "mac", "egg.icns")      # made by mac/build_release.sh from public/egg.svg
    if os.path.exists(icns): shutil.copy(icns, os.path.join(res, "egg.icns"))
    run(["codesign", "--force", "--deep", "--sign", "-", app])    # ad-hoc: arm64 refuses unsigned code

    out = os.path.join(stage, "EggIsland")            # the folder inside the zip
    os.makedirs(out)
    shutil.move(app, os.path.join(out, "EggIsland.app"))
    licenses = [(os.path.join(HERE, "LICENSE"), "LICENSE.txt"),
                (os.path.join(sdl_prefix or "", "LICENSE.txt"), "SDL2-LICENSE.txt"),
                (os.path.join(FONT_DIR, "NotoSans-OFL.txt"), "NotoSans-LICENSE.txt"),
                (os.path.join(FONT_DIR, "DejaVu-LICENSE.txt"), "DejaVuSans-LICENSE.txt")]
    for src, dst in licenses:
        if not os.path.exists(src): sys.exit("missing license file %s" % src)
        shutil.copy(src, os.path.join(out, dst))
    shutil.copy(os.path.join(HERE, "egg_island.cfg.example"), out)
    text = open(public_file("release_readme_mac.txt"), encoding="utf-8").read().replace("{VERSION}", version)
    open(os.path.join(out, "README.txt"), "w", encoding="utf-8", newline="\n").write(text)
    zpath = os.path.join(HERE, "dist", "EggIsland-%s-macos.zip" % version)
    if os.path.exists(zpath): os.remove(zpath)
    run(["ditto", "-c", "-k", "--keepParent", out, zpath])         # keeps the bundle's modes and signature
    run(["lipo", "-info", os.path.join(out, "EggIsland.app", "Contents", "MacOS", "EggIsland")])
    run(["otool", "-L", os.path.join(out, "EggIsland.app", "Contents", "MacOS", "EggIsland")])
    print("release:", zpath, os.path.getsize(zpath), "bytes")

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
    if "--release" in args and "--linux" in args:
        release_linux(find_cc(args), args[args.index("--version") + 1] if "--version" in args else "0.0.0",
                      args[args.index("--sdl-prefix") + 1] if "--sdl-prefix" in args else None)
        return
    if "--release" in args and "--mac" in args:
        release_mac(args[args.index("--version") + 1] if "--version" in args else "0.0.0",
                    args[args.index("--sdl-prefix") + 1] if "--sdl-prefix" in args else None)
        return
    zig = find_zig(args[args.index("--zig") + 1] if "--zig" in args else None)
    if "--release" in args:
        release(zig, args[args.index("--version") + 1] if "--version" in args else "0.0.0")
        return
    rom = os.path.abspath(args[0])
    build(zig, rom, args)
    if "--verify" in args: verify(rom)

if __name__ == "__main__":
    main()

"""Build the PC executable: python tools/pcbuild.py [--lift] [-j N]

1. (--lift, or when missing) tools/lift.py --out build/pc/lifted --chunks   -> lifted_NNN.c + lifted.h + lifted_syms.h
2. compile every lifted chunk and every pc/*.c with gcc (w64devkit from the sibling project, or PATH), only when the source
   changed (content hash), in parallel
3. link build/pc/tfk.exe
Deploys game/TFK_PC.exe + SDL2.dll. First run: game/TFK_PC.exe --extract <rom.nds> (or just start it: it asks for the ROM). PC_HEADLESS=1 PC_SECS=n runs without a window.
"""
import concurrent.futures as cf, glob, hashlib, os, re, subprocess, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = os.path.join(ROOT, "build", "pc")
# portable MinGW-w64 (gcc): this workspace's tools\, then the shared folder named by CPP_DEPS_DIR (w64devkit\ inside it), then whatever gcc is on PATH
KIT = ""   # (empty: gcc.exe etc. are looked up on PATH)
for _root in (os.path.join(ROOT, "tools"), os.environ.get("CPP_DEPS_DIR")):
    if _root and os.path.exists(os.path.join(_root, "w64devkit", "bin", "gcc.exe")):
        KIT = os.path.join(_root, "w64devkit", "bin")
        break
ENV = dict(os.environ, PATH=(KIT + os.pathsep if KIT else "") + os.environ["PATH"])
SDL = os.path.join(ROOT, "third_party", "SDL2", "x86_64-w64-mingw32")
INC = ["-I" + os.path.join(SDL, "include", "SDL2"), "-I" + os.path.join(B, "lifted"), "-I" + os.path.join(ROOT, "tools", "lift_rt"), "-I" + os.path.join(ROOT, "pc"), "-I" + os.path.join(ROOT, "build", "generated")]
CFLAGS = ["-O1", "-g", "-DRT_HOSTED", "-std=gnu11"] + INC
# the hand written sources are compiled with warnings on; the lifted chunks are generated code and stay quiet
# (-Wformat-truncation: the snprintf calls into fixed path buffers truncate on purpose rather than overflow)
WARN = ["-Wall", "-Wextra", "-Wno-format-truncation"]


_INC_DIRS = [os.path.join(ROOT, "pc"), os.path.join(ROOT, "tools", "lift_rt"), os.path.join(B, "lifted"), os.path.join(ROOT, "build", "generated")]
_inc_cache = {}


def _local_includes(path):
    """the project headers a file includes, transitively (so that editing a header rebuilds only the files that use it)"""
    if path in _inc_cache: return _inc_cache[path]
    found, todo = [], [path]
    seen = set()
    while todo:
        f = todo.pop()
        if f in seen or not os.path.exists(f): continue
        seen.add(f)
        for m in re.finditer(rb'^\s*#\s*include\s+"([^"]+)"', open(f, "rb").read(), re.M):
            for d in [os.path.dirname(f)] + _INC_DIRS:
                h = os.path.join(d, m.group(1).decode())
                if os.path.exists(h): found.append(h); todo.append(h); break
    _inc_cache[path] = sorted(set(found))
    return _inc_cache[path]


def compile_one(src):
    obj = os.path.join(B, "obj", os.path.relpath(src, ROOT).replace(os.sep, "_").replace(":", "") + ".o")
    stamp = obj + ".hash"
    flags = CFLAGS + (WARN if os.path.dirname(src) == os.path.join(ROOT, "pc") else ["-w"])
    if "texneural" in src:
        flags = [f for f in flags if f != "-O1"] + ["-O3", "-mavx2", "-mfma"]
    h = hashlib.sha1("\0".join(flags).encode() + open(src, "rb").read() + b"".join(open(f, "rb").read() for f in _local_includes(src))).hexdigest()
    if os.path.exists(obj) and os.path.exists(stamp) and open(stamp).read() == h:
        return obj, False
    r = subprocess.run([os.path.join(KIT, "gcc.exe"), *flags, "-c", src, "-o", obj], capture_output=True, text=True, env=ENV)
    if r.returncode:
        print(r.stderr[-3000:]); sys.exit(1)
    if r.stderr:
        print(r.stderr, file=sys.stderr)                    # warnings: the object is good, but they should be fixed
    else:
        open(stamp, "w").write(h)                           # a file with warnings is compiled (and reported) again next time
    return obj, True


def main():
    jobs = 8
    if "-j" in sys.argv: jobs = int(sys.argv[sys.argv.index("-j") + 1])
    if "--lift" in sys.argv or not os.path.exists(os.path.join(B, "lifted", "lifted.h")):
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "lift.py"), "--out", os.path.join(B, "lifted"), "--chunks"], check=True)
        for ov in ("ov000", "ov001", "ov002", "ov003"):
            subprocess.run([sys.executable, os.path.join(ROOT, "tools", "lift.py"), "--module", ov, "--out", os.path.join(B, "lifted"), "--chunks"], check=True)
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "gen_structs.py")], check=True)      # build/generated/game_structs.h
    os.makedirs(os.path.join(B, "obj"), exist_ok=True)
    srcs = sorted(glob.glob(os.path.join(B, "lifted", "*.c"))) + sorted(glob.glob(os.path.join(ROOT, "pc", "*.c")))
    with cf.ThreadPoolExecutor(jobs) as ex:
        res = list(ex.map(compile_one, srcs))
    print(f"compiled {sum(1 for _, n in res if n)} of {len(res)} files")
    r = subprocess.run([os.path.join(KIT, "gcc.exe"), "-mwindows", "-e", "mainCRTStartup", "-o", os.path.join(B, "tfk.exe")] + [o for o, _ in res] + ["-L" + os.path.join(SDL, "lib"), "-lSDL2", "-lpthread", "-lcomdlg32", "-lwinmm", "-lopengl32", "-lgdi32"], capture_output=True, text=True, env=ENV)
    if r.returncode:
        print(r.stderr[-3000:]); sys.exit(1)
    import shutil
    shutil.copy(os.path.join(SDL, "bin", "SDL2.dll"), os.path.join(B, "SDL2.dll")) if os.path.exists(os.path.join(SDL, "bin", "SDL2.dll")) else shutil.copy(os.path.join(ROOT, "bin", "SDL2.dll"), os.path.join(B, "SDL2.dll"))
    # the launcher: Win32 GUI, extractor linked in, system DLLs only
    ldir = os.path.join(ROOT, "pc", "launcher")
    rr = subprocess.run([os.path.join(KIT, "windres.exe"), "--preprocessor", "gcc -E -xc-header -DRC_INVOKED", "launcher.rc", "-O", "coff", "-o", os.path.relpath(os.path.join(B, "launcher_res.o"), ldir).replace(os.sep, "/")], capture_output=True, text=True, env=ENV, cwd=ldir)       # relative paths: windres hands them unquoted to the preprocessor
    if rr.returncode: print(rr.stderr[-3000:]); sys.exit(1)
    lr = subprocess.run([os.path.join(KIT, "gcc.exe"), "-O2", "-mavx2", "-mfma", *WARN, "-mwindows", "-static-libgcc", os.path.join(ldir, "launcher.c"), os.path.join(ROOT, "pc", "extract.c"), os.path.join(ROOT, "pc", "remaster.c"), os.path.join(ROOT, "pc", "texremaster.c"), os.path.join(ROOT, "pc", "texneural.c"), os.path.join(ROOT, "pc", "imgproc.c"), os.path.join(ROOT, "pc", "remaster2d.c"), os.path.join(ROOT, "pc", "upscale2d.c"), os.path.join(ROOT, "pc", "pc_util.c"), os.path.join(ROOT, "pc", "pc_env.c"), os.path.join(B, "launcher_res.o"),
                         "-o", os.path.join(B, "TFK_Launcher.exe"), "-lgdi32", "-lcomdlg32", "-lshell32", "-luser32"], capture_output=True, text=True, env=ENV)
    if lr.returncode: print(lr.stderr[-3000:]); sys.exit(1)
    if lr.stderr: print(lr.stderr, file=sys.stderr)
    game = os.path.join(ROOT, "game"); os.makedirs(game, exist_ok=True)
    shutil.copy(os.path.join(B, "TFK_Launcher.exe"), os.path.join(game, "TFK_Launcher.exe")); subprocess.run([os.path.join(KIT, "strip.exe"), os.path.join(game, "TFK_Launcher.exe")], env=ENV)       # the runnable game folder: exe + SDL2.dll (data/ and saves/ are created next to them)
    shutil.copy(os.path.join(B, "tfk.exe"), os.path.join(game, "TFK_PC.exe")); subprocess.run([os.path.join(KIT, "strip.exe"), os.path.join(game, "TFK_PC.exe")], env=ENV); shutil.copy(os.path.join(B, "SDL2.dll"), os.path.join(game, "SDL2.dll"))
    audio = os.path.join(game, "data", "audio_hd"); os.makedirs(audio, exist_ok=True)      # which HD master replaces which track
    shutil.copy(os.path.join(ROOT, "config", "audio", "music_tracks.csv"), os.path.join(audio, "music_tracks.csv"))
    print("built", os.path.join(B, "tfk.exe"), "->", os.path.join(game, "TFK_PC.exe"))


if __name__ == "__main__":
    main()

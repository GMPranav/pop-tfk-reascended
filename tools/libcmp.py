import os, sys, glob, subprocess
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decomp_files
from libscan import ar_members, elf_text
root = decomp_files.compile_root()
sdk = root + r"\tools\nitrosdk_extract"
ccroot = root + r"\tools\mwcc_extract\mwccarm"
scr = os.path.dirname(os.path.abspath(__file__))
libdir = sdk + r"\lib\ARM9-TS\Release"
libs = sys.argv[1].split(",") if len(sys.argv) > 1 else ["librtc", "libsnd", "libmath", "libmi", "libos", "libpxi", "libfx", "libgx"]
only = sys.argv[2].split(",") if len(sys.argv) > 2 else None

# collect (lib, objname, ref .text bytes, source path)
srcmap = {}
for p in glob.glob(sdk + r"\build\libraries\**\*.c", recursive=True):
    srcmap.setdefault(os.path.basename(p)[:-2], []).append(p)
refs = []
for l in libs:
    for name, body in ar_members(libdir + "\\" + l + ".a"):
        t = elf_text(body)
        if not t: continue
        base = name[:-2] if name.endswith(".o") else name
        if base in srcmap:
            refs.append((l, base, t.get(".text", b""), srcmap[base]))
print(len(refs), "objects with source found", flush=True)

env = dict(os.environ); env["LM_LICENSE_FILE"] = ccroot + r"\license.dat"
base_flags = ["-lang", "c", "-proc", "arm946e", "-nothumb", "-nopic", "-nopid", "-interworking",
              "-O4", "-inline", "on,noauto", "-opt", "speed", "-char", "signed", "-enum", "int",
              "-stdkeywords", "off", "-Cpp_exceptions", "off", "-msgstyle", "gcc", "-w", "off",
              "-DSDK_ARM9", "-DSDK_TS", "-DSDK_RELEASE", "-DSDK_CODE_ARM", "-DSDK_CW", "-DSDK_CW_WA_CONSTPOOLS",
              "-i-", "-i", sdk + r"\include", "-i", root + r"\tools\stubinc"]
cands = []
for v in ("1.2", "2.0"):
    for d in sorted(os.listdir(os.path.join(ccroot, v))):
        if only and (v + "/" + d) not in only: continue
        cands.append((v + "/" + d, os.path.join(ccroot, v, d)))
def txt(o):
    t = elf_text(open(o, "rb").read())
    return t.get(".text", b"") if t else None
for name, d in cands:
    exe = os.path.join(d, "mwccarm.exe")
    flags = list(base_flags)
    if name.startswith("2.0"): flags += ["-ipa", "file"]
    same = tot = fail = 0
    for l, base, ref, srcs in refs:
        o = scr + r"\c.o"
        if os.path.exists(o): os.remove(o)
        s = srcs[0]
        inc = [x for x in (os.path.dirname(os.path.dirname(s)) + r"\include",) if os.path.isdir(x)]
        try:
            subprocess.run([exe, "-c"] + flags + sum([["-i", x] for x in inc], []) + [s, "-o", o], capture_output=True, text=True, cwd=d, env=env, timeout=40)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/F", "/IM", "mwccarm.exe"], capture_output=True); fail += 1; continue
        if not os.path.exists(o): fail += 1; continue
        t = txt(o); tot += 1
        if t == ref: same += 1
    print(f"{name:12s} identical .text {same}/{tot}  (compile fail {fail})", flush=True)

import os, sys, glob, subprocess, struct, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decomp_files
from libscan import elf_text
root = decomp_files.compile_root()
b2 = root + r"\third_party\box2d_201\Box2D\Source"
ccroot = root + r"\tools\mwcc_extract\mwccarm"
scr = os.path.dirname(os.path.abspath(__file__))
arm9 = open(root + r"\extract\arm9\arm9.bin", "rb").read()

def norm(data):
    n = len(data) // 4
    ws = list(struct.unpack("<%dI" % n, data[:n*4]))
    out = []
    for w in ws:
        top = (w >> 24) & 0xF
        c = w >> 28
        if top in (0xA, 0xB) and c != 0xF:   # b / bl
            w &= 0xFF000000
        elif c == 0xF and top in (0xA, 0xB):  # blx imm
            w &= 0xFF000000
        out.append(w)
    return out

K = int(os.environ.get("K", "6"))   # words per window
rom = norm(arm9)
index = set(tuple(rom[i:i+K]) for i in range(len(rom) - K))
print("rom windows", len(index), "K", K, flush=True)

srcs = sorted(p for p in glob.glob(b2 + r"\**\*.cpp", recursive=True) if "Examples" not in p)
env = dict(os.environ); env["LM_LICENSE_FILE"] = ccroot + r"\license.dat"
incs = [b2] + [p for p in glob.glob(b2 + r"\**", recursive=True) if os.path.isdir(p)]

def flags_for(opt, name, extra):
    f = ["-lang", "c++", "-proc", "arm946e", "-interworking", "-nopic", "-nopid", "-char", "signed", "-enum", "int",
         "-Cpp_exceptions", "off", "-msgstyle", "gcc", "-w", "off", "-fp", "soft", "-nothumb",
         "-DTARGET_FLOAT32_IS_FIXED", "-i-"]
    for d in incs: f += ["-i", d]
    f += ["-i", root + r"\tools\stubinc_cpp"]
    f += opt
    if name.startswith("2.0"): f += ["-ipa", "file"]
    return f + extra

variants = {
    "O4p": ["-O4,p"],
    "O4s": ["-O4,s"],
    "O4p-inl-on": ["-O4,p", "-inline", "on,noauto"],
    "O4s-inl-on": ["-O4,s", "-inline", "on,noauto"],
    "O2": ["-O2"],
    "O0": ["-O0"],
}
names = sys.argv[1].split(",")
vsel = sys.argv[2].split(",") if len(sys.argv) > 2 else list(variants)
for name in names:
    d = os.path.join(ccroot, *name.split("/")); exe = os.path.join(d, "mwccarm.exe")
    for v in vsel:
        tot = hit = ok = 0
        for s in srcs:
            o = scr + r"\b2.o"
            if os.path.exists(o): os.remove(o)
            try:
                subprocess.run([exe, "-c"] + flags_for(variants[v], name, ["-i", os.path.dirname(s)]) + [s, "-o", o], capture_output=True, text=True, cwd=d, env=env, timeout=60)
            except subprocess.TimeoutExpired:
                subprocess.run(["taskkill", "/F", "/IM", "mwccarm.exe"], capture_output=True); continue
            if not os.path.exists(o): continue
            ok += 1
            t = elf_text(open(o, "rb").read()) or {}
            for sec, data in t.items():
                ws = norm(data)
                for i in range(0, len(ws) - K):
                    tot += 1
                    if tuple(ws[i:i+K]) in index: hit += 1
        print(f"{name:10s} {v:11s} compiled {ok}/{len(srcs)}  windows {hit}/{tot} ({100*hit/max(tot,1):.1f}%)", flush=True)

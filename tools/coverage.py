"""Project coverage report: python tools/coverage.py
Per module (arm9 main = sdk + engine groups, ov000..ov003) and for arm7: functions and code bytes matched.
Needs build/delinks (dsd delink) and build/<unit>.o (tools/mwbuild.py); matching logic is tools/cmpobj.py."""
import glob, os, sys, collections
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n"); cm = {"__file__": "tools/cmpobj.py"}; exec(src, cm)
mods = collections.OrderedDict((k, [0, 0, 0, 0]) for k in ("main", "ov000", "ov001", "ov002", "ov003"))   # mf, tf, mb, tb
for t in sorted(glob.glob("build/delinks/*/*.o") + glob.glob("build/delinks/*/*/*.o")):
    unit = os.path.relpath(t, "build/delinks")[:-2].replace("\\", "/")
    if unit.startswith("_dsd_gap"):
        continue
    mod = unit.split("/")[0]
    mod = mod if mod in mods else "main"
    r = cm["compare"](unit) or {}
    for n, (code, mk) in cm["parse"](t).items():
        m = mods[mod]
        m[1] += 1; m[3] += len(code)
        if r.get(n) == "match":
            m[0] += 1; m[2] += len(code)
tf = sum(m[1] for m in mods.values()); tb = sum(m[3] for m in mods.values())
mf = sum(m[0] for m in mods.values()); mb = sum(m[2] for m in mods.values())
print(f"{'module':8s} {'functions':>16s} {'code bytes':>20s}")
for k, (a, b, c, d) in mods.items():
    print(f"{k:8s} {a:6d}/{b:<6d} {100 * a / max(b, 1):5.1f}%  {c:8d}/{d:<8d} {100 * c / max(d, 1):5.1f}%")
print(f"{'arm9':8s} {mf:6d}/{tf:<6d} {100 * mf / max(tf, 1):5.1f}%  {mb:8d}/{tb:<8d} {100 * mb / max(tb, 1):5.1f}%")
a7 = n7 = 0
for ln in open("config/arm7/symbols_from_sdk_component.txt"):
    if not ln.startswith("#"):
        n7 += 1; a7 += int(ln.split("size:0x")[1].split()[0], 16)
print(f"{'arm7':8s} {n7:6d}/{n7:<6d} 100.0%  {a7:8d}/{a7:<8d} 100.0%   (stock SDK component, byte-identical: python tools/arm7.py)")

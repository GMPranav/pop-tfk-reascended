"""Compile every onyx unit that has hand-written source in both optimisation modes and report per unit/function
which mode matches. Strips '#pragma optimize_for_size' so the mode comes only from the command line.
usage: python tools/modescan.py"""
import glob, json, os, re, shutil, subprocess, sys
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n"); cm = {"__file__": "tools/cmpobj.py"}; exec(src, cm)
MODES = {"speed": "-O4 -inline on,noauto -opt speed", "space": "-O4 -inline on,noauto -opt space"}
SRC = "decomp/src/onyx"
bk = {}
for f in glob.glob(SRC + "/*.cpp") + glob.glob(SRC.replace("/src/", "/generated/") + "/*.inc"):
    t = open(f).read(); bk[f] = t
    open(f, "w").write(re.sub(r"#pragma optimize_for_size (on|reset)\n", "", t))
res = {}
try:
    for mode, opt in MODES.items():
        os.environ["MW_OPT"] = opt
        subprocess.run([sys.executable, "tools/mwbuild.py", "onyx/"], capture_output=True)
        for t in sorted(glob.glob("build/delinks/onyx/*.o")):
            unit = os.path.basename(t)[:-2]
            if not os.path.exists(f"build/onyx/{unit}.o"): continue
            r = cm["compare"]("onyx/" + unit) or {}
            res.setdefault(unit, {})[mode] = {k: v for k, v in r.items()}
finally:
    for f, t in bk.items(): open(f, "w").write(t)
    os.environ.pop("MW_OPT", None)
json.dump(res, open("out/modescan.json", "w"), indent=1)
sp = sc = both = 0
for unit, d in res.items():
    a = {k for k, v in d["speed"].items() if v == "match"}; b = {k for k, v in d["space"].items() if v == "match"}
    only_a, only_b = a - b, b - a
    if only_b or only_a:
        print(f"{unit}: speed-only {len(only_a)}, space-only {len(only_b)} {sorted(only_b)[:4]}")
    sp += len(only_a); sc += len(only_b); both += len(a & b)
print(f"matches in both modes {both}, speed only {sp}, space only {sc}")

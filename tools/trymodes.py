"""Compile one unit under both optimisation modes and report how listed functions fare.
usage: python tools/trymodes.py <unit e.g. g024_tu032-034> func_XXXXXXXX [...]
Pragmas in the source are ignored (stripped for the test). Use the result to decide whether the function needs
'#pragma optimize_for_size on' / 'reset' around it."""
import os, re, subprocess, sys
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n"); cm = {"__file__": "tools/cmpobj.py"}; exec(src, cm)
unit, funcs = sys.argv[1], sys.argv[2:]
paths = [p for p in (f"decomp/src/onyx/{unit}.cpp", f"decomp/generated/onyx/{unit}.inc") if os.path.exists(p)]
orig = {p: open(p).read() for p in paths}
for p in paths:
    open(p, "w").write(re.sub(r"#pragma optimize_for_size (on|reset)\n", "", orig[p]))
try:
    for mode in ("speed", "space"):
        os.environ["MW_OPT"] = f"-O4 -inline on,noauto -opt {mode}"
        subprocess.run([sys.executable, "tools/mwbuild.py", "onyx/" + unit], capture_output=True)
        r = cm["compare"]("onyx/" + unit) or {}
        print(mode, {f: r.get(f, "?") for f in funcs})
finally:
    for p in paths:
        open(p, "w").write(orig[p])
    os.environ.pop("MW_OPT", None)
    subprocess.run([sys.executable, "tools/mwbuild.py", "onyx/" + unit], capture_output=True)

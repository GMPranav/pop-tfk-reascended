"""Find generated functions that do not match and add them to out/gen_fail.txt so gen_trivial.py stops emitting them.
usage: python tools/gen_prune.py     (then re-run gen_trivial.py / mwbuild.py)"""
import glob, os, re
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n"); cm = {"__file__": "tools/cmpobj.py"}; exec(src, cm)
fail_path = "out/gen_fail.txt"
fails = set(open(fail_path).read().split()) if os.path.exists(fail_path) else set()
new = 0
for f in sorted(glob.glob("decomp/generated/*/*.inc")):
    gen = open(f).read()
    names = set(re.findall(r"\b((?:func_(?:ov\d+_)?[0-9a-f]{8})|(?:__sinit_(?:ov\d+_)?[0-9a-f]{8}))\s*\([^;{]*\)\s*\{", gen))
    r = cm["compare"](os.path.basename(os.path.dirname(f)) + "/" + os.path.basename(f)[:-4]) or {}
    for n in names:
        if r.get(n) not in (None, "match") and n not in fails:
            fails.add(n); new += 1
os.makedirs(os.path.dirname(fail_path), exist_ok=True)
open(fail_path, "w").write("\n".join(sorted(fails)) + "\n")
print(f"{new} newly pruned, {len(fails)} total in {fail_path}")

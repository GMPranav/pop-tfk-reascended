"""Rank unmatched engine functions by call count: python tools/rank.py [minsize maxsize [count]]"""
import re, glob, os, sys, collections
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n"); cm = {"__file__": "tools/cmpobj.py"}; exec(src, cm)
lo = int(sys.argv[1], 0) if len(sys.argv) > 1 else 0x40
hi = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0xC0
cnt = int(sys.argv[3]) if len(sys.argv) > 3 else 30
calls = collections.Counter()
for ln in open("config/arm9/relocs.txt"):
    m = re.match(r"from:0x[0-9a-f]+ kind:arm_(?:call|branch) to:0x([0-9a-f]+) module:main", ln)
    if m: calls[int(m.group(1), 16)] += 1
out = []
for t in sorted(glob.glob("build/delinks/onyx/*.o")):
    unit = os.path.basename(t)[:-2]
    r = cm["compare"]("onyx/" + unit) or {}
    for n, (code, mk) in cm["parse"](t).items():
        if r.get(n) == "match" or not lo <= len(code) <= hi or not n.startswith("func_"): continue
        out.append((calls[int(n[5:], 16)], len(code), n, unit))
out.sort(reverse=True)
for c in out[:cnt]: print(*c)

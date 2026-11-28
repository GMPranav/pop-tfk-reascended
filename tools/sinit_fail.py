"""List why unmatched __sinit_* stubs do not decode: python tools/sinit_fail.py"""
import sys, glob, os, struct, collections
sys.path.insert(0, "tools")
import sinit_decode as sd
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n"); cm = {"__file__": "tools/cmpobj.py"}; exec(src, cm)
ns = {"__file__": "tools/gen_trivial.py"}; exec(open("tools/gen_trivial.py").read().split("\nmain()\n")[0], ns)
cnt = collections.Counter(); ex = {}
for t in sorted(glob.glob("build/delinks/onyx/*.o")):
    rls = ns["reloc_names"](t); r = cm["compare"]("onyx/" + os.path.basename(t)[:-2]) or {}
    for n, (c, mk) in cm["parse"](t).items():
        if not n.startswith("__sinit") or r.get(n) == "match": continue
        w = list(struct.unpack("<%dI" % (len(c) // 4), c)); sd.FAIL.clear()
        if sd.decode(w, rls.get(n) or {}, ns["KNOWN_SIGS"]) is None:
            f = sd.FAIL[-1] if sd.FAIL else ("none", 0)
            k = f[0] if not all(c in "0123456789abcdef" for c in f[0]) else "%08x" % (int(f[0], 16) & 0xFFF00000 | 0)
            cnt[k] += 1; ex.setdefault(k, (n, t, f))
for k, v in cnt.most_common(): print(v, k, ex[k][0], os.path.basename(ex[k][1]), ex[k][2])
import collections as _c
print(_c.Counter(str(e[2][2:]) for e in ex.values() if e[2][0]=="bl-expr"))

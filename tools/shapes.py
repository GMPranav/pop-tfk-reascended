"""Cluster unmatched engine functions by instruction shape: python tools/shapes.py [maxsize] [top]
Immediates in load/store offsets and relocated words are masked so that functions that differ only in a field
offset or callee fall in the same cluster."""
import glob, os, struct, sys, collections
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n"); cm = {"__file__": "tools/cmpobj.py"}; exec(src, cm)
maxsize = int(sys.argv[1], 0) if len(sys.argv) > 1 else 0x40
top = int(sys.argv[2]) if len(sys.argv) > 2 else 25
cl = collections.defaultdict(list)
for t in sorted(glob.glob("build/delinks/onyx/*.o")):
    unit = os.path.basename(t)[:-2]
    r = cm["compare"]("onyx/" + unit) or {}
    for n, (code, mk) in cm["parse"](t).items():
        if r.get(n) == "match" or len(code) > maxsize or len(code) % 4: continue
        w = struct.unpack("<%dI" % (len(code) // 4), code)
        sig = []
        for i, x in enumerate(w):
            if i * 4 in mk: sig.append("RELOC" if mk[i * 4] == "any" else "BL")
            elif (x >> 26) & 3 == 1: sig.append("%08x" % (x & 0xFFFFF000))          # ldr/str: mask offset
            elif (x & 0x0E000000) == 0x02000000 and (x & 0x0FE00000) in (0x02800000, 0x02400000): sig.append("%08x" % (x & 0xFFFFF000))  # add/sub imm
            else: sig.append("%08x" % x)
        cl[tuple(sig)].append((unit, n))
rows = sorted(cl.items(), key=lambda kv: -len(kv[1]))
print(len(rows), "shapes,", sum(len(v) for v in cl.values()), "functions")
for sig, fl in rows[:top]:
    print(len(fl), fl[0], " ".join(sig))

"""Summarise the function trace written by the PC build: python tools/ringsummary.py [ring.txt] [tail=250]

Drops the per-frame interrupt chatter and collapses repeats, so what the game threads were last doing is readable."""
import re, sys
names = {}
for f in ("config/arm9/symbols.txt", "config/arm9/itcm/symbols.txt") + tuple(f"config/arm9/overlays/ov00{i}/symbols.txt" for i in range(4)):
    for ln in open(f):
        m = re.match(r"(\S+) kind:function.*addr:0x([0-9a-f]+)", ln)
        if m:
            names.setdefault(int(m.group(2), 16), m.group(1))
skip = {0x1ff8000, 0x208a91c, 0x207506c, 0x2003e3c}
path = sys.argv[1] if len(sys.argv) > 1 else "build/pc/ring.txt"
tail = int(sys.argv[2]) if len(sys.argv) > 2 else 250
ring = [a for a in (int(x, 16) for x in open(path).read().split()) if a not in skip]
out, prev, n = [], None, 0
for a in ring[-tail:]:
    nm = names.get(a, f"{a:08x}")
    if nm == prev:
        n += 1; out[-1] = f"{nm}x{n + 1}"; continue
    prev, n = nm, 0
    out.append(nm)
print(len(ring), "entries;", " ".join(out))

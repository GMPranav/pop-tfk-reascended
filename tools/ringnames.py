"""Print a function-entry trace from the PC build with symbol names: python tools/ringnames.py ring.txt [start] [count] [--collapse]

The ring file is written by build/pc/tfk.exe when PC_RING_FILE is set. --collapse merges consecutive repeats ("name x12").
"""
import os, re, sys

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
import gnames
names = gnames.load_names()[0]
args = [a for a in sys.argv[1:] if not a.startswith("--")]
ring = [int(x, 16) for x in open(args[0]).read().split()]
start = int(args[1]) if len(args) > 1 else 0
count = int(args[2]) if len(args) > 2 else 200
out, prev, n = [], None, 0
for i, a in enumerate(ring[start:start + count], start):
    if "--collapse" in sys.argv and a == prev:
        n += 1
        out[-1] = f"{names.get(a, hex(a))} x{n + 1}"
        continue
    prev, n = a, 0
    out.append(names.get(a, f"{a:08x}"))
print(f"{len(ring)} entries")
print(" ".join(out))

"""Annotate a PC-build card trace with ROM file names: PC_TRACE_CARD=1 build/pc/tfk.exe . rom.nds 2>&1 | python tools/cardlog.py rom.nds"""
import glob, re, struct, sys
rom = open(sys.argv[1] if len(sys.argv) > 1 else glob.glob("*.nds")[0], "rb").read()
fnt_off, fnt_sz, fat_off, fat_sz = struct.unpack_from("<4I", rom, 0x40)
fat = [struct.unpack_from("<2I", rom, fat_off + 8 * i) for i in range(fat_sz // 8)]
names = {}
def walk(did, path):
    sub, first, parent = struct.unpack_from("<IHH", rom, fnt_off + 8 * (did & 0xfff))
    p, fid = fnt_off + sub, first
    while True:
        l = rom[p]; p += 1
        if l == 0: break
        d = l & 0x80; l &= 0x7f
        nm = rom[p:p + l].decode("latin1"); p += l
        if d:
            cid = struct.unpack_from("<H", rom, p)[0]; p += 2
            walk(cid, path + nm + "/")
        else:
            names[fid] = path + nm; fid += 1
walk(0xf000, "")
def where(off):
    for i, (s, e) in enumerate(fat):
        if s <= off < e:
            return f"{names.get(i, i)}+{off - s:#x}"
    return "(not a file: " + ("fnt/fat/arm9/overlay area)" if off < 0x100000 else "?)")
last = None
for ln in sys.stdin:
    m = re.match(r"\[card\] read rom ([0-9a-f]+) len ([0-9a-f]+) -> ([0-9a-f]+)", ln)
    if m:
        off, n, dst = int(m.group(1), 16), int(m.group(2), 16), m.group(3)
        w = where(off)
        key = w.split("+")[0]
        if off < 0x14a000 and n <= 16: continue                  # FNT/FAT walking noise
        print(f"{off:08x} len {n:06x} -> {dst}  {w}")

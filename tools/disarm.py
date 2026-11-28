"""Disassembles functions of the game's arm9 binary with names, struct field labels and callers.
  python tools/disarm.py 0x0203126c [more addresses or names] [--callers] [--max N]
Names come from config/arm9/symbols.txt and config/names/functions.txt; a function declared `this=Hero` there gets its `[rX, #off]` accesses
labelled with the field names of config/names/structs.txt. Needs capstone and game/data/arm9.bin (after an extraction)."""
import bisect, os, re, struct, sys
sys.path.append(os.path.dirname(os.path.abspath(__file__)))          # appended, not inserted: tools/ must not shadow the stdlib
import gnames
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

BASE = 0x02000000
data = open(os.path.join(gnames.ROOT, "game", "data", "arm9.bin"), "rb").read()
names, this, notes = gnames.load_names()
structs = gnames.load_structs()
md = Cs(CS_ARCH_ARM, CS_MODE_ARM); md.detail = True
starts = sorted(a for a in names if a >= BASE)


def owner(a):
    i = bisect.bisect_right(starts, a) - 1
    return starts[i] if i >= 0 else None


def resolve(arg):
    try: return int(arg, 16)
    except ValueError:
        for a, n in names.items():
            if n == arg: return a
    raise SystemExit("unknown function " + arg)


def disassemble(addr, limit=400):
    out, struct_name = [], this.get(addr)
    off = addr - BASE
    for i in md.disasm(data[off:off + limit * 4], addr):
        extra = ""
        m = re.match(r"#?(0x[0-9a-f]+)$", i.op_str)
        if i.mnemonic in ("bl", "b", "blx") and m:
            t = int(m.group(1), 16); extra = names.get(t, "")
        if struct_name:
            mm = re.search(r"\[r\d+, #(-?0x[0-9a-f]+)\]", i.op_str) or (re.search(r"^r\d+, r\d+, #(0x[0-9a-f]+)$", i.op_str) if i.mnemonic == "add" else None)
            if mm:
                f = gnames.field_at(structs, struct_name, int(mm.group(1), 16))
                if f: extra = "%s.%s" % (struct_name, f)
        out.append("%08x  %-8s%s%s" % (i.address, i.mnemonic, i.op_str, ("   ; " + extra) if extra else ""))
        if (i.mnemonic == "bx" and "lr" in i.op_str) or (i.mnemonic in ("pop", "ldm") and "pc" in i.op_str and i.cc == 15): break
    return out


def callers(target):
    res = set()
    for o in range(0, len(data) - 4, 4):
        w = struct.unpack("<I", data[o:o + 4])[0]
        if (w >> 24) & 0xf == 0xb and (w >> 28) <= 0xe:
            imm = w & 0xffffff
            if imm & 0x800000: imm -= 1 << 24
            if BASE + o + 8 + imm * 4 == target: res.add(owner(BASE + o))
    return sorted(x for x in res if x)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    limit = int(sys.argv[sys.argv.index("--max") + 1]) if "--max" in sys.argv else 400
    if "--max" in sys.argv: args = [a for a in args if a != str(limit)]
    for a in args:
        addr = resolve(a)
        print("=====", hex(addr), names.get(addr, ""), ("  # " + notes[addr]) if addr in notes else "")
        if "--callers" in sys.argv: print("called by:", ", ".join("%s(%#x)" % (names.get(c, "?"), c) for c in callers(addr)))
        print("\n".join(disassemble(addr, limit)))

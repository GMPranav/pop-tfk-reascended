"""Function-by-function comparison of a compiled unit against its delinked target.

target  = build/delinks/<unit>.o   (original code, from dsd delink)
compiled= build/<unit>.o           (our source, from mwbuild.py)
Words that carry relocations are masked (branches keep the opcode byte), exactly like a linker
would resolve them, so a function is 'match' when the instruction stream is identical.

usage: python tools/cmpobj.py [unit-substring ...] [-v]
"""
import json, os, struct, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CALL = (1, 10, 28, 29)


def parse(path):
    b = open(path, "rb").read()
    shoff, = struct.unpack_from("<I", b, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x2E)
    secs = [struct.unpack_from("<IIIIIIIIII", b, shoff + i * shentsize) for i in range(shnum)]
    def nm(s, tab=None):
        o = secs[shstrndx][4] + s[0]
        return b[o:b.index(b"\0", o)].decode()
    names = [nm(s) for s in secs]
    masks = {}
    for s in secs:
        if s[1] in (4, 9):
            step = 12 if s[1] == 4 else 8
            m = masks.setdefault(s[7], {})
            for o in range(0, s[5], step):
                off, info = struct.unpack_from("<II", b, s[4] + o)
                m[off] = "call" if (info & 0xFF) in CALL else "any"
    funcs = {}
    order = {}
    for s in secs:
        if s[1] == 2:
            strt = secs[s[6]]
            for o in range(0, s[5], 16):
                n_, val, sz, inf, oth, shn = struct.unpack_from("<IIIBBH", b, s[4] + o)
                if (inf & 0xF) == 2 and 0 < shn < shnum and sz:
                    name = b[strt[4] + n_:b.index(b"\0", strt[4] + n_)].decode()
                    sec = secs[shn]
                    start = sec[4] + (val & ~1)
                    code = b[start:start + sz]
                    off0 = (val & ~1)
                    mk = {k - off0: v for k, v in masks.get(shn, {}).items() if off0 <= k < off0 + sz}
                    funcs[name] = (code, mk)
                    order[name] = (shn, val)
    parse.order = order
    return funcs


def norm(code, mask):
    n = len(code) // 4
    ws = list(struct.unpack("<%dI" % n, code[:n * 4]))
    for off, kind in mask.items():
        j = off // 4
        if j < n:
            ws[j] = (ws[j] & 0xFF000000) if kind == "call" else 0
    return ws


def compare(unit, verbose=False):
    t = os.path.join(ROOT, "build", "delinks", unit + ".o")
    c = os.path.join(ROOT, "build", unit + ".o")
    if not os.path.exists(t):
        return None
    if not os.path.exists(c):
        return None
    tf = parse(t); to = parse.order
    cf = parse(c); co = parse.order
    res = {}
    # delink renames local functions to func_XXXXXXXX; pair those with our unmatched
    # functions by size in order of appearance (our names are the source's static names)
    spare = sorted((n for n in cf if n not in tf), key=lambda n: co[n])
    alias = {}
    pend = sorted((n for n in tf if n not in cf), key=lambda n: to[n])
    for name in pend:        # same size first, then fall back to order
        for s_ in spare:
            if len(cf[s_][0]) == len(tf[name][0]):
                alias[name] = s_; spare.remove(s_); break
    for name, (code, mk) in tf.items():
        name_c = alias.get(name, name)
        if name_c not in cf:
            res[name] = "missing"
            continue
        ccode, cmk = cf[name_c]
        if len(ccode) != len(code):
            res[name] = f"size {len(code):#x} vs {len(ccode):#x}"
        elif norm(code, {**cmk, **mk}) == norm(ccode, {**mk, **cmk}):
            res[name] = "match"
        else:
            a, b = norm(code, {**cmk, **mk}), norm(ccode, {**mk, **cmk})
            res[name] = f"diff ({sum(x != y for x, y in zip(a, b))}/{len(a)} words)"
    return res


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("-")]
    verbose = "-v" in sys.argv
    units = [u["name"] for u in json.load(open(os.path.join(ROOT, "objdiff.json")))["units"]]
    tot = mt = 0
    perfect = 0
    for u in units:
        if u.startswith("_dsd_gap") or (args and not any(a in u for a in args)):
            continue
        r = compare(u)
        if r is None:
            continue
        m = sum(v == "match" for v in r.values())
        tot += len(r); mt += m
        perfect += (m == len(r))
        flag = "100%" if m == len(r) else f"{m}/{len(r)}"
        print(f"{flag:>6} {u}")
        if verbose:
            for k, v in r.items():
                if v != "match":
                    print(f"         {k}: {v}")
    print(f"functions matched {mt}/{tot}, units fully matching {perfect}")


main()

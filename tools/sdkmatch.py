"""Locate Nitro SDK 4.2 prebuilt-library functions inside arm9.bin.

CodeWarrior emits one ELF section per function (all named ".text"), with RELA
relocations. For every such function in lib/ARM9-TS/Release/*.a (ARM-mode
variants) we mask relocated words (branches keep their opcode byte, other
relocated words are ignored) and search the ROM. Output out/sdk_matches.json:
one entry per library object with the matched functions (rom address, size,
name) and the object's span, i.e. true translation-unit boundaries.

usage: python tools/sdkmatch.py
"""
import glob, json, os, struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SDK = os.path.join(ROOT, "tools", "nitrosdk_extract")
ARM9 = os.path.join(ROOT, "extract", "arm9", "arm9.bin")
BASE = 0x02000000
K = 3
CALL_TYPES = (1, 10, 28, 29)  # PC24, THM_CALL?, CALL, JUMP24


def ar_members(path):
    d = open(path, "rb").read()
    p, names = 8, b""
    while p < len(d):
        h = d[p:p + 60]
        name = h[:16].decode("latin1").strip()
        size = int(h[48:58])
        body = d[p + 60:p + 60 + size]
        p += 60 + size + (size & 1)
        if name == "//":
            names = body
            continue
        if name in ("/", ""):
            continue
        if name.startswith("/") and name[1:].isdigit():
            o = int(name[1:])
            name = names[o:names.index(b"\n", o)].decode("latin1")
        yield name.rstrip("/"), body


def parse_functions(b):
    """yield (section name, bytes, {word idx: kind}, [(symname, off, size)]) per exec section"""
    if b[:4] != b"\x7fELF":
        return
    shoff, = struct.unpack_from("<I", b, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x2E)
    secs = [struct.unpack_from("<IIIIIIIIII", b, shoff + i * shentsize) for i in range(shnum)]
    def nm(s):
        o = secs[shstrndx][4] + s[0]
        return b[o:b.index(b"\0", o)].decode()
    names = [nm(s) for s in secs]
    masks = {}
    syms = {}
    for i, s in enumerate(secs):
        if s[1] == 4:  # RELA
            m = masks.setdefault(s[7], {})
            for o in range(0, s[5], 12):
                off, info, add = struct.unpack_from("<III", b, s[4] + o)
                m[off // 4] = "call" if (info & 0xFF) in CALL_TYPES else "any"
        elif s[1] == 9:  # REL
            m = masks.setdefault(s[7], {})
            for o in range(0, s[5], 8):
                off, info = struct.unpack_from("<II", b, s[4] + o)
                m[off // 4] = "call" if (info & 0xFF) in CALL_TYPES else "any"
        elif s[1] == 2:
            strt = secs[s[6]]
            for o in range(0, s[5], 16):
                n_, val, sz, inf, oth, shn = struct.unpack_from("<IIIBBH", b, s[4] + o)
                if 0 < shn < shnum and (inf & 0xF) in (0, 2):
                    n = b[strt[4] + n_:b.index(b"\0", strt[4] + n_)].decode()
                    if n and not n.startswith("$"):
                        syms.setdefault(shn, []).append((n, val, sz))
    for i, s in enumerate(secs):
        if s[1] == 1 and (s[2] & 4) and names[i] in (".text", ".init"):
            yield names[i], b[s[4]:s[4] + s[5]], masks.get(i, {}), syms.get(i, [])


def main():
    rom = open(ARM9, "rb").read()
    nw = len(rom) // 4
    rw = struct.unpack("<%dI" % nw, rom[:nw * 4])
    idx = {}
    for i in range(nw - K):
        idx.setdefault(rw[i:i + K], []).append(i)

    libdir = os.path.join(SDK, "lib", "ARM9-TS", "Release")
    libs = [l for l in sorted(glob.glob(libdir + os.sep + "*.a")) if ".thumb" not in l]
    objs = {}  # (obj name, first-seen lib) -> info
    stats = dict(funcs=0, uniq=0, amb=0, miss=0, skipped=0)
    seen_obj_pos = {}
    for lib in libs:
        lname = os.path.basename(lib)
        for mname, body in ar_members(lib):
            funcs = list(parse_functions(body))
            if not funcs:
                continue
            res = []
            for sec, data, mask, syms in funcs:
                n = len(data) // 4
                stats["funcs"] += 1
                if n < 2:
                    stats["skipped"] += 1
                    continue
                w = struct.unpack("<%dI" % n, data[:n * 4])
                k = min(K, n)
                anchor = None
                for i in range(n - k + 1):
                    if all((i + j) not in mask for j in range(k)):
                        anchor = i
                        break
                if anchor is None:
                    stats["skipped"] += 1
                    continue
                key = w[anchor:anchor + k]
                cand = idx.get(key, []) if k == K else []
                hits = []
                for p in cand:
                    s = p - anchor
                    if s < 0 or s + n > nw:
                        continue
                    ok = True
                    for j in range(n):
                        m = mask.get(j)
                        if m == "any":
                            continue
                        r = rw[s + j]
                        if m == "call":
                            if (r >> 24) != (w[j] >> 24) and (r >> 28) != 0xF:
                                ok = False
                                break
                        elif r != w[j]:
                            ok = False
                            break
                    if ok:
                        hits.append(s)
                fname = syms[0][0] if syms else "?"
                if len(hits) == 1:
                    stats["uniq"] += 1
                    res.append((hits[0], n, fname, len(data) != n * 4))
                elif len(hits) > 1:
                    stats["amb"] += 1
                else:
                    stats["miss"] += 1
            if res:
                # `res` is in ELF order here (functions appended in order). The linker deadstrips
                # unused functions but keeps order, so keep the longest subsequence whose ROM
                # addresses are strictly increasing; drop the rest as coincidental matches.
                import bisect
                tails, best = [], []  # patience LIS with back-pointers
                prev = [-1] * len(res)
                tail_idx = []
                for i, (s, n, fname, _) in enumerate(res):
                    pos = bisect.bisect_left(tails, s)
                    if pos == len(tails):
                        tails.append(s); tail_idx.append(i)
                    else:
                        tails[pos] = s; tail_idx[pos] = i
                    prev[i] = tail_idx[pos - 1] if pos else -1
                chain, i = [], tail_idx[-1]
                while i != -1:
                    chain.append(res[i]); i = prev[i]
                chain.reverse()
                # also require the chain to be compact (< 8x the object's retained code + 4KB)
                lo = chain[0][0]; hi = chain[-1][0] + chain[-1][1]
                if hi - lo > 8 * sum(c[1] for c in chain) + 1024:
                    continue
                ent = seen_obj_pos.setdefault(lo, {"obj": mname, "libs": [], "span": [BASE + lo * 4, BASE + hi * 4],
                                                  "funcs": {}, "nfuncs_in_obj": len(funcs), "dropped": len(res) - len(chain)})
                if lname not in ent["libs"]:
                    ent["libs"].append(lname)
                for s, n, fname, _ in chain:
                    ent["funcs"][hex(BASE + s * 4)] = [n * 4, fname]
    out = sorted(seen_obj_pos.values(), key=lambda e: e["span"][0])
    os.makedirs(os.path.join(ROOT, "out"), exist_ok=True)
    json.dump(out, open(os.path.join(ROOT, "out", "sdk_matches.json"), "w"), indent=1)
    covered = sum(sum(v[0] for v in e["funcs"].values()) for e in out)
    print(stats)
    print(f"{len(out)} library objects located, {covered} bytes of matched functions "
          f"({100*covered/len(rom):.1f}% of arm9)")


main()

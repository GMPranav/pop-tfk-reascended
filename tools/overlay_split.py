"""Split an overlay into translation-unit groups, same method as engine_split.py (ctor table + sinit anchors).

usage: python tools/overlay_split.py ov000 [ov001 ...]

For each overlay this reads config/arm9/overlays/<ov>/{symbols,relocs,delinks}.txt and extract/arm9_overlays/<ov>.bin,
anchors every __sinit_* in .ctor order to its slice of .data/.bss, derives a consistent chain of anchored text
functions, cuts the gaps where the fewest shared-global loads cross, and rewrites the overlay's delinks.txt as

    <section list>                      (kept from the dsd-generated file)
    <ov>/gNNN_tuA-B.cpp: .text .init .ctor [.data]    (one block per group)

The text before the first and after the last group is attached to the first / last group so the overlay is covered.
"""
import bisect, collections, os, re, struct, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = 0x02148BC0
SEC_RE = re.compile(r"^\s+\.(\w+)\s+start:0x([0-9a-f]+) end:0x([0-9a-f]+)")


def lis_nondecreasing(vals):
    tails, tidx, prev = [], [], [-1] * len(vals)
    for i, v in enumerate(vals):
        p = bisect.bisect_right(tails, v)
        if p == len(tails):
            tails.append(v); tidx.append(i)
        else:
            tails[p] = v; tidx[p] = i
        prev[i] = tidx[p - 1] if p else -1
    out, i = [], tidx[-1] if tidx else -1
    while i != -1:
        out.append(i); i = prev[i]
    return out[::-1]


def split(ov):
    d = os.path.join(ROOT, "config", "arm9", "overlays", ov)
    dl = open(os.path.join(d, "delinks.txt")).read().split("\n")
    sec = {}
    header = []
    for ln in dl:
        m = SEC_RE.match(ln)
        if m and not ln.rstrip().endswith(":"):
            sec[m.group(1)] = (int(m.group(2), 16), int(m.group(3), 16))
            header.append(ln)
        elif ln.strip() and not ln.startswith(" ") and ln.rstrip().endswith(":"):
            break                       # a previous run already wrote file blocks; keep only the section list
    TEXT, INIT, CTOR = sec["text"], sec.get("init"), sec.get("ctor")
    SECS = {k: v for k, v in sec.items() if k in ("rodata", "data", "bss") and v[1] > v[0]}
    funcs = []
    for ln in open(os.path.join(d, "symbols.txt")):
        m = re.match(r"(\S+) kind:function\((\w+),size=0x([0-9a-f]+)\) addr:0x([0-9a-f]+)", ln)
        if m:
            funcs.append((int(m.group(4), 16), int(m.group(3), 16), m.group(1)))
    funcs.sort()
    starts = [f[0] for f in funcs]

    def fidx(a):
        i = bisect.bisect_right(starts, a) - 1
        if i >= 0 and funcs[i][0] <= a < funcs[i][0] + funcs[i][1]:
            return i

    rom = open(os.path.join(ROOT, "extract", "arm9_overlays", ov + ".bin"), "rb").read()
    nctor = (CTOR[1] - CTOR[0]) // 4 if CTOR else 0
    ctors = [struct.unpack_from("<I", rom, CTOR[0] - BASE + 4 * i)[0] for i in range(nctor)]
    loads = collections.defaultdict(set)
    for ln in open(os.path.join(d, "relocs.txt")):
        m = re.match(r"from:0x([0-9a-f]+) kind:load to:0x([0-9a-f]+) module:overlay\(\d+\)", ln)
        if m:
            i = fidx(int(m.group(1), 16))
            if i is not None:
                loads[i].add(int(m.group(2), 16))

    anchors = {}
    for sname, (lo, hi) in SECS.items():
        raw = []
        for k, s in enumerate(ctors):
            i = fidx(s)
            dd = [t for t in loads[i] if lo <= t < hi] if i is not None else []
            raw.append(min(dd) if dd else None)
        idxs = [k for k in range(nctor) if raw[k] is not None]
        keep = lis_nondecreasing([raw[k] for k in idxs])
        anchors[sname] = [(raw[idxs[j]], idxs[j]) for j in keep]

    def tu_of(sname, addr):
        a = anchors[sname]
        if not a:
            return None
        j = bisect.bisect_right([x[0] for x in a], addr) - 1
        return a[j][1] if j >= 0 else None

    cand = []
    for i, f in enumerate(funcs):
        if not (TEXT[0] <= f[0] < TEXT[1]):
            continue
        tus = []
        for t in loads.get(i, ()):
            for sname, (lo, hi) in SECS.items():
                if lo <= t < hi:
                    k = tu_of(sname, t)
                    if k is not None:
                        tus.append(k)
        if tus and len(set(tus)) == 1:
            cand.append((i, tus[0]))
    keep = lis_nondecreasing([k for _, k in cand])
    chain = [cand[j] for j in keep]
    first, last = collections.OrderedDict(), {}
    for i, k in chain:
        first.setdefault(k, i)
        last[k] = i
    tus_anch = list(first)
    if not tus_anch:
        print(f"{ov}: no anchors, keeping a single unit")
        groups = [{"k0": 0, "k1": max(nctor, 1), "a": 0, "b": len(funcs) - 1}]
    else:
        groups = [{"k0": k, "k1": (tus_anch[n + 1] if n + 1 < len(tus_anch) else nctor), "a": first[k], "b": last[k]}
                  for n, k in enumerate(tus_anch)]
    text_idx = [i for i, f in enumerate(funcs) if TEXT[0] <= f[0] < TEXT[1]]
    # cut points: fewest shared-global loads crossing
    owners = collections.defaultdict(list)
    for i, ts in loads.items():
        for t in ts:
            if any(lo <= t < hi for lo, hi in SECS.values()):
                owners[t].append(i)
    cross = collections.Counter()
    for t, fl in owners.items():
        if 2 <= len(fl) <= 4:
            fl = sorted(fl)
            for c in range(fl[0] + 1, fl[-1] + 1):
                cross[c] += 1
    for n in range(len(groups) - 1):
        lo, hi = groups[n]["b"] + 1, groups[n + 1]["a"]
        c = min(range(lo, hi + 1), key=lambda c: (cross[c], abs(c - (lo + hi) // 2)))
        groups[n]["end_f"] = c
        groups[n + 1]["start_f"] = c
    groups[0]["start_f"] = text_idx[0]
    groups[-1]["end_f"] = text_idx[-1] + 1
    blocks = []
    initstarts = [ctors[g["k0"]] if g["k0"] < nctor else (INIT[0] if INIT else 0) for g in groups] + [INIT[1] if INIT else 0]
    initstarts[0] = INIT[0] if INIT else initstarts[0]
    da = anchors.get("data", [])

    def data_start(k):
        for a, kk in da:
            if kk >= k:
                return a, kk

    for n, g in enumerate(groups):
        a, b = g["start_f"], g["end_f"]
        t0 = funcs[a][0] if n else TEXT[0]
        t1 = funcs[b - 1][0] + funcs[b - 1][1] if n + 1 < len(groups) else TEXT[1]
        lines = [f"{ov}/g{n:03d}_tu{g['k0']:03d}-{g['k1']:03d}.cpp:", f"    .text       start:0x{t0:08x} end:0x{t1:08x}"]
        if INIT:
            lines.append(f"    .init       start:0x{initstarts[n]:08x} end:0x{initstarts[n + 1]:08x}")
        if CTOR and nctor:
            lines.append(f"    .ctor       start:0x{CTOR[0] + 4 * g['k0']:08x} end:0x{CTOR[0] + 4 * min(g['k1'], nctor):08x}")
        if "data" in SECS and da:
            s = data_start(g["k0"])
            e = data_start(g["k1"]) if n + 1 < len(groups) else None
            if s and s[1] < g["k1"]:
                lines.append(f"    .data       start:0x{(SECS['data'][0] if n == 0 else s[0]):08x} end:0x{(e[0] if e else SECS['data'][1]):08x}")
        blocks.append("\n".join(lines))
    open(os.path.join(d, "delinks.txt"), "w").write("\n".join(header) + "\n\n" + "\n\n".join(blocks) + "\n")
    sizes = sorted(g_t1 - g_t0 for g_t0, g_t1 in [(int(re.search(r"\.text\s+start:0x([0-9a-f]+) end:0x([0-9a-f]+)", b).group(1), 16),
                                                  int(re.search(r"\.text\s+start:0x([0-9a-f]+) end:0x([0-9a-f]+)", b).group(2), 16)) for b in blocks])
    print(f"{ov}: {len(funcs)} functions, {nctor} ctors, anchors {{{', '.join(f'{k}: {len(v)}' for k, v in anchors.items())}}}, "
          f"{len(groups)} groups, text bytes min {sizes[0]:#x} median {sizes[len(sizes) // 2]:#x} max {sizes[-1]:#x}")


if __name__ == "__main__":
    for ov in sys.argv[1:]:
        split(ov)

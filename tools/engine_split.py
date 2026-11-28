"""Provisional split of the Ubisoft/Onyx part of ARM9 into translation-unit groups.

Idea (validated on this binary): every TU with global constructors contributes one
__sinit_* function to .init and one entry to .ctor, in link order. The sinit of TU k
initialises data that lives in TU k's slice of .data/.bss, and those slices are laid out
in the same order. So:
  1. anchors[section][k] = lowest address in <section> that sinit k loads (kept monotone)
  2. any text function whose data/bss loads all fall into one TU slice is an "anchor" for that TU
  3. text order follows TU order, so the longest non-decreasing subsequence of anchors
     is a consistent skeleton; stray references to extern globals are dropped
  4. a group = an anchored TU plus the ctor-less/anchor-less TUs that follow it; text
     boundaries inside the uncertain gap between two groups are cut where the fewest
     'same-file' hints (shared global loads) cross
SDK objects found by sdkmatch.py are fixed units and never merged into a group.

usage: python tools/engine_split.py     (writes out/engine_units.json)
"""
import bisect, collections, json, os, re, struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CFG = os.path.join(ROOT, "config", "arm9")
BASE = 0x02000000
TEXT = (0x02000bf0, 0x0210ee5c)
INIT = (0x0210ee5c, 0x02118e6c)
RODATA = (0x02118e6c, 0x02120c70)
CTOR = (0x02120c70, 0x02120f18)
DATA = (0x02120f20, 0x02135020)
BSS = (0x02135020, 0x02148bc0)
SECS = {"rodata": RODATA, "data": DATA, "bss": BSS}


def load_funcs():
    fs = []
    for ln in open(os.path.join(CFG, "symbols.txt")):
        m = re.match(r"(\S+) kind:function\((\w+),size=0x([0-9a-f]+)\) addr:0x([0-9a-f]+)", ln)
        if m:
            fs.append((int(m.group(4), 16), int(m.group(3), 16), m.group(1)))
    fs.sort()
    return fs


def lis_nondecreasing(vals):
    """indices of a longest non-decreasing subsequence"""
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


def main():
    funcs = load_funcs()
    starts = [f[0] for f in funcs]

    def fidx(a):
        i = bisect.bisect_right(starts, a) - 1
        if i >= 0 and funcs[i][0] <= a < funcs[i][0] + funcs[i][1]:
            return i

    rom = open(os.path.join(ROOT, "extract", "arm9", "arm9.bin"), "rb").read()
    nctor = (CTOR[1] - CTOR[0]) // 4
    ctors = [struct.unpack_from("<I", rom, CTOR[0] - BASE + 4 * i)[0] for i in range(nctor)]

    loads = collections.defaultdict(set)
    for ln in open(os.path.join(CFG, "relocs.txt")):
        m = re.match(r"from:0x([0-9a-f]+) kind:load to:0x([0-9a-f]+) module:main", ln)
        if m:
            i = fidx(int(m.group(1), 16))
            if i is not None:
                loads[i].add(int(m.group(2), 16))

    # SDK objects (fixed units)
    sdk = []
    txt = open(os.path.join(CFG, "delinks.txt")).read()
    for m in re.finditer(r"^(sdk/\S+):\n\s+\.text\s+start:0x([0-9a-f]+) end:0x([0-9a-f]+)", txt, re.M):
        sdk.append((m.group(1), int(m.group(2), 16), int(m.group(3), 16)))
    sdk.sort(key=lambda x: x[1])
    # The SDK libs' own data/bss slices (referenced by matched SDK functions) are excluded from
    # anchoring, and every function touching them is SDK code. That defines the SDK text block.
    sdk_data = {"data": [], "bss": []}
    for i, f in enumerate(funcs):
        if any(s <= f[0] < e for _, s, e in sdk):
            for t in loads.get(i, ()):
                for nm in ("data", "bss"):
                    if SECS[nm][0] <= t < SECS[nm][1]:
                        sdk_data[nm].append(t)
    sdk_rng = {nm: (min(v), max(v) + 4) for nm, v in sdk_data.items() if v}
    def is_sdk_addr(t):
        return any(lo <= t < hi for lo, hi in sdk_rng.values())
    touch = [f[0] for i, f in enumerate(funcs) if TEXT[0] <= f[0] < TEXT[1] and any(is_sdk_addr(t) for t in loads.get(i, ()))]
    sdk_lo = min([sdk[0][1]] + touch) if sdk else 0
    sdk_hi = max([sdk[-1][2]] + [a + 4 for a in touch]) if sdk else 0
    print(f"SDK data ranges {{k: (hex(a), hex(b)) for k, (a, b) in sdk_rng.items()}} -> SDK text block {sdk_lo:#x}-{sdk_hi:#x}")
    def in_sdk(a):
        return sdk_lo <= a < sdk_hi

    # 1. per-section anchors from sinit loads
    anchors = {}
    for sname, (lo, hi) in SECS.items():
        raw = []
        for k, s in enumerate(ctors):
            i = fidx(s)
            d = [t for t in loads[i] if lo <= t < hi] if i is not None else []
            raw.append(min(d) if d else None)
        idxs = [k for k in range(nctor) if raw[k] is not None]
        keep = lis_nondecreasing([raw[k] for k in idxs])
        anchors[sname] = [(raw[idxs[j]], idxs[j]) for j in keep]
    for s, a in anchors.items():
        print(f"anchors {s}: {len(a)}")

    def tu_of(sname, addr):
        a = anchors[sname]
        if not a:
            return None
        j = bisect.bisect_right([x[0] for x in a], addr) - 1
        return a[j][1] if j >= 0 else None

    # 2. anchored text functions
    cand = []
    for i, f in enumerate(funcs):
        if not (TEXT[0] <= f[0] < TEXT[1]) or in_sdk(f[0]):
            continue
        tus = []
        for t in loads.get(i, ()):
            for sname, (lo, hi) in SECS.items():
                if lo <= t < hi:
                    k = None if is_sdk_addr(t) else tu_of(sname, t)
                    if k is not None:
                        tus.append(k)
        if tus and len(set(tus)) == 1:
            cand.append((i, tus[0]))
    keep = lis_nondecreasing([k for _, k in cand])
    chain = [cand[j] for j in keep]
    # a TU cannot straddle the SDK block: if its anchors sit on both sides keep the larger side
    byk = collections.defaultdict(list)
    for i, k in chain:
        byk[k].append(i)
    drop = set()
    for k, il in byk.items():
        before = [i for i in il if funcs[i][0] < sdk_lo]
        after = [i for i in il if funcs[i][0] >= sdk_hi]
        if before and after:
            drop.update(after if len(before) >= len(after) else before)
    chain = [(i, k) for i, k in chain if i not in drop]
    print(f"dropped {len(drop)} anchors that straddled the SDK block")
    print(f"anchor candidates {len(cand)}, consistent chain {len(chain)} ({100*len(chain)/max(1,len(cand)):.0f}%)")

    # 3. groups: first anchored function per TU, in order
    first = collections.OrderedDict()
    last = {}
    for i, k in chain:
        first.setdefault(k, i)
        last[k] = i
    tus_anch = list(first)
    groups = []  # each: dict(tu_first, tu_last_excl, f_first, f_last)
    for n, k in enumerate(tus_anch):
        groups.append({"k0": k, "k1": (tus_anch[n + 1] if n + 1 < len(tus_anch) else nctor),
                       "a": first[k], "b": last[k]})
    # 4. cut points in the gap between group n and n+1: candidate cut c in (b_n, a_{n+1}]
    def hint_edges():
        owners = collections.defaultdict(list)
        for i, ts in loads.items():
            for t in ts:
                if any(lo <= t < hi for lo, hi in SECS.values()):
                    owners[t].append(i)
        edges = []
        for t, fl in owners.items():
            if 2 <= len(fl) <= 4:
                fl = sorted(fl)
                edges.append((fl[0], fl[-1]))
        return edges
    edges = hint_edges()
    cross = collections.Counter()
    for a, b in edges:
        for c in range(a + 1, b + 1):
            cross[c] += 1  # a cut before function c separates a..b
    for n, g in enumerate(groups):
        g["start_f"] = g["a"] if n == 0 else None
    def best_cut(lo, hi):
        return min(range(lo, hi + 1), key=lambda c: (cross[c], abs(c - (lo + hi) // 2)))
    fb = bisect.bisect_left(starts, sdk_lo)           # first function inside the SDK block
    fe = bisect.bisect_left(starts, sdk_hi)           # first function after it
    for n in range(len(groups) - 1):
        lo, hi = groups[n]["b"] + 1, groups[n + 1]["a"]   # cut before function c, lo <= c <= hi
        if lo <= fb and fe <= hi and fb < fe:             # the SDK block sits inside this gap
            groups[n]["end_f"] = best_cut(lo, fb)
            groups[n + 1]["start_f"] = best_cut(fe, hi)
        else:
            c = best_cut(lo, hi)
            groups[n]["end_f"] = c          # exclusive
            groups[n + 1]["start_f"] = c
    groups[-1]["end_f"] = groups[-1]["b"] + 1
    # extend first/last to code-region edges so nothing is orphaned inside the Ubisoft block
    out = []
    for g in groups:
        a, b = g["start_f"], g["end_f"]
        out.append({
            "tu": [g["k0"], g["k1"]],
            "text": [funcs[a][0], funcs[b - 1][0] + funcs[b - 1][1]],
            "nfuncs": b - a,
            "sinit": [ctors[g["k0"]], None],
        })
    # splice sdk region: a group must not contain sdk functions
    for g in out:
        if g["text"][0] < sdk_hi and g["text"][1] > sdk_lo:
            print("WARNING group overlaps SDK region", hex(g["text"][0]), hex(g["text"][1]))
    # .init range per group = from sinit of first TU to sinit of next group's first TU
    initstarts = [ctors[g["tu"][0]] for g in out] + [INIT[1]]
    for n, g in enumerate(out):
        g["init"] = [initstarts[n], initstarts[n + 1]]
        g["ctor"] = [CTOR[0] + 4 * g["tu"][0], CTOR[0] + 4 * g["tu"][1]]
    # .data range per group via data anchors (first anchored TU >= k0)
    da = anchors["data"]
    def data_start(k):
        for a, kk in da:
            if kk >= k:
                return a, kk
    for n, g in enumerate(out):
        s = data_start(g["tu"][0])
        e = data_start(g["tu"][1]) if n + 1 < len(out) else None
        g["data"] = None
        if s and (s[1] < g["tu"][1]):
            g["data"] = [s[0], e[0] if e else DATA[1]]
    os.makedirs(os.path.join(ROOT, "out"), exist_ok=True)
    json.dump({"groups": out, "n_ctors": nctor}, open(os.path.join(ROOT, "out", "engine_units.json"), "w"), indent=1)
    sizes = sorted(g["text"][1] - g["text"][0] for g in out)
    print(f"{len(out)} groups; text bytes min {sizes[0]:x} median {sizes[len(sizes)//2]:x} max {sizes[-1]:x}")
    covered = sum(g["text"][1] - g["text"][0] for g in out)
    print(f"covered {covered} bytes of {TEXT[1]-TEXT[0]} text ({100*covered/(TEXT[1]-TEXT[0]):.1f}%)")


main()

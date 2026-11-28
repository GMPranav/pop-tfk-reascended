"""Brute-force the declaration order of a function's locals until the compiled code matches.

When a hand-written function is structurally right but only register numbers (or stack slots) differ,
the order in which locals are declared decides the allocation. Mark the declarations in the source:

    // DECL-BEGIN
    TNode *y;
    int comp;
    TPair p;
    // DECL-END

Rules for the marked block: one declaration per line, no initialisers (assign afterwards), and no line that
depends on another (e.g. `TPair *pv = &p;` is not allowed; declare `TPair *pv;` and assign later).
The block is permuted; every ordering is built and compared against the original (cmpobj.py logic, relocations
masked). The best ordering (fewest differing words, 0 = match) is written back, markers kept.

usage:  python tools/declsearch.py <unit> <func> [--max N] [--mode speed|space|file] [--first LINE]
  unit   e.g. g003_tu003-004 (file decomp/src/onyx/<unit>.cpp)
  func   e.g. func_02009af0  (the DECL block must be inside this function's body; first block after its name is used)
  --max N      cap on orderings tried (default 720); above the cap a deterministic random sample is used
  --first LINE pin that exact declaration line to the first position (repeatable) to shrink the search
"""
import itertools, os, random, re, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n")
cm = {"__file__": os.path.join(ROOT, "tools", "cmpobj.py")}
exec(compile(src, "cmpobj", "exec"), cm)


def score(unit, func):
    subprocess.run([sys.executable, "tools/mwbuild.py", "onyx/" + unit], capture_output=True)
    r = (cm["compare"]("onyx/" + unit) or {}).get(func, "?")
    if r == "match":
        return 0, r
    m = re.search(r"diff \((\d+)/", r)
    if m:
        return int(m.group(1)), r
    return 10_000, r


def main():
    args = sys.argv[1:]
    if len(args) < 2:
        print(__doc__)
        sys.exit(1)
    unit, func = args[0], args[1]
    cap = 720
    pins = []
    i = 2
    while i < len(args):
        if args[i] == "--max":
            cap = int(args[i + 1]); i += 2
        elif args[i] == "--first":
            pins.append(args[i + 1].strip()); i += 2
        else:
            i += 1
    path = f"decomp/src/onyx/{unit}.cpp"
    text = open(path).read()
    start = text.index(func + "(")
    b = text.index("// DECL-BEGIN", start)
    e = text.index("// DECL-END", b)
    bline_end = text.index("\n", b) + 1
    lines = [l for l in text[bline_end:e].split("\n") if l.strip()]
    head, tail = text[:bline_end], text[text.rindex("\n", 0, e) + 1:]
    fixed = [l for l in lines if l.strip() in pins]
    free = [l for l in lines if l.strip() not in pins]
    perms = list(itertools.permutations(free))
    if len(perms) > cap:
        random.Random(1).shuffle(perms)
        perms = perms[:cap]
    best = None
    try:
        for n, pr in enumerate(perms):
            block = "\n".join(fixed + list(pr)) + "\n"
            open(path, "w").write(head + block + tail)
            sc, r = score(unit, func)
            if best is None or sc < best[0]:
                best = (sc, block, r)
                print(f"[{n + 1}/{len(perms)}] best so far: {r}", flush=True)
            if sc == 0:
                break
    finally:
        if best:
            open(path, "w").write(head + best[1] + tail)
            score(unit, func)       # leave the object files consistent with the written source
    print("result:", best[2] if best else "nothing tried")
    print(best[1] if best else "")


main()

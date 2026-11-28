"""How much of a raw binary is explained by (a) SDK prebuilt-library functions and (b) already matched engine functions?
usage: python tools/binmatch.py <bin> [<bin> ...]
Functions are located by masked-word comparison (relocated words ignored, branch words keep the opcode byte)."""
import glob, os, struct, sys, collections
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = open(os.path.join(ROOT, "tools", "sdkmatch.py")).read().replace("\nmain()\n", "\n")
sm = {"__file__": os.path.join(ROOT, "tools", "sdkmatch.py")}
exec(compile(src, "sdkmatch", "exec"), sm)
K = 3
libdir = os.path.join(ROOT, "tools", "nitrosdk_extract", "lib", "ARM9-TS", "Release")
funcs = []   # (name, words, mask)
for lib in sorted(glob.glob(libdir + os.sep + "*.a")):
    if ".thumb" in lib: continue
    for mname, body in sm["ar_members"](lib):
        for sec, data, mask, syms in sm["parse_functions"](body):
            n = len(data) // 4
            if n >= 4:
                funcs.append((syms[0][0] if syms else "?", struct.unpack("<%dI" % n, data[:n * 4]), mask))
# also the matched engine functions (from the delinked/compiled objects)
cm_src = open(os.path.join(ROOT, "tools", "cmpobj.py")).read().replace("\nmain()\n", "\n")
cm = {"__file__": os.path.join(ROOT, "tools", "cmpobj.py")}
exec(compile(cm_src, "cmpobj", "exec"), cm)
os.chdir(ROOT)
for t in sorted(glob.glob("build/delinks/onyx/*.o")):
    unit = os.path.basename(t)[:-2]
    r = cm["compare"]("onyx/" + unit) or {}
    for n, (code, mk) in cm["parse"](t).items():
        if r.get(n) == "match" and len(code) % 4 == 0 and len(code) >= 16:
            ws = struct.unpack("<%dI" % (len(code) // 4), code)
            mask = {o // 4: ("call" if k == "call" else "any") for o, k in mk.items()}
            funcs.append(("eng:" + n, ws, mask))
for path in sys.argv[1:]:
    rom = open(path, "rb").read()
    nw = len(rom) // 4
    rw = struct.unpack("<%dI" % nw, rom[:nw * 4])
    idx = collections.defaultdict(list)
    for i in range(nw - K):
        idx[rw[i:i + K]].append(i)
    cov = bytearray(nw)
    hits = 0
    for name, w, mask in funcs:
        n = len(w)
        anchor = next((i for i in range(n - K + 1) if all((i + j) not in mask for j in range(K))), None)
        if anchor is None: continue
        for p in idx.get(w[anchor:anchor + K], []):
            s = p - anchor
            if s < 0 or s + n > nw: continue
            ok = True
            for j in range(n):
                m = mask.get(j)
                if m == "any": continue
                x = rw[s + j]
                if m == "call":
                    if (x >> 24) != (w[j] >> 24) and (x >> 28) != 0xF: ok = False; break
                elif x != w[j]: ok = False; break
            if ok:
                hits += 1
                for j in range(n): cov[s + j] = 1
    print(f"{os.path.basename(path)}: {len(rom)} bytes, {sum(cov) * 4} bytes ({100 * sum(cov) * 4 / len(rom):.1f}%) covered by {hits} function hits")

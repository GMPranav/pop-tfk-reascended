"""Turn out/sdk_matches.json into dsd config changes.

- config/arm9/delinks.txt: one file block per located SDK object (non-overlapping,
  sorted by address), named sdk/<lib>/<object>.c. Original kept in delinks.txt.orig.
- config/arm9/symbols.txt: matched functions renamed from func_XXXXXXXX to their SDK names.

usage: python tools/apply_sdk.py
"""
import json, os, re, shutil

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CFG = os.path.join(ROOT, "config", "arm9")


def libname(l):
    l = re.sub(r"\.a$", "", l)
    l = re.sub(r"^lib", "", l)
    return re.sub(r"_TS\d*$", "", l)


def main():
    for f in ("delinks.txt", "symbols.txt"):
        orig = os.path.join(CFG, f + ".orig")
        if not os.path.exists(orig):
            shutil.copyfile(os.path.join(CFG, f), orig)
    objs = json.load(open(os.path.join(ROOT, "out", "sdk_matches.json")))
    # prefer objects with more identified functions; drop anything overlapping an accepted one
    objs.sort(key=lambda e: (-len(e["funcs"]), e["span"][0]))
    accepted = []
    for e in objs:
        a, b = e["span"]
        if any(a < y and x < b for x, y in (o["span"] for o in accepted)):
            continue
        accepted.append(e)
    accepted.sort(key=lambda e: e["span"][0])

    lines = open(os.path.join(CFG, "delinks.txt.orig")).read().rstrip("\n").split("\n")
    seen = set()
    for e in accepted:
        name = f"sdk/{libname(e['libs'][0])}/{e['obj'][:-2] if e['obj'].endswith('.o') else e['obj']}.c"
        if name in seen:
            name = name[:-2] + f"_{e['span'][0]:08x}.c"
        seen.add(name)
        a, b = e["span"]
        lines += ["", f"{name}:", f"    .text       start:0x{a:08x} end:0x{b:08x}"]
    open(os.path.join(CFG, "delinks.txt"), "w").write("\n".join(lines) + "\n")

    ren = {}
    cnt = {}
    for e in accepted:
        for addr, (sz, fname) in e["funcs"].items():
            if fname and fname != "?":
                ren[int(addr, 16)] = fname
                cnt[fname] = cnt.get(fname, 0) + 1
    out = []
    n = 0
    for ln in open(os.path.join(CFG, "symbols.txt.orig")).read().split("\n"):
        m = re.match(r"(\S+) kind:function\(.*addr:0x([0-9a-fA-F]+)", ln)
        if m and int(m.group(2), 16) in ren:
            a = int(m.group(2), 16)
            nm = ren[a]
            if cnt[nm] > 1:
                nm = f"{nm}_{a:08x}"
            ln = nm + ln[len(m.group(1)):]
            n += 1
        out.append(ln)
    open(os.path.join(CFG, "symbols.txt"), "w").write("\n".join(out))
    print(f"{len(accepted)} SDK objects written to delinks.txt, {n} functions renamed")


main()

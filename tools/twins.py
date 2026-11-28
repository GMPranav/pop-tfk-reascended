"""Twin propagation: copy the source of a matched function to byte-identical twins elsewhere.

Header-defined / inlined code is compiled once per translation unit, so the same function appears many times with only
its callee and data symbols differing. Two functions are twins when their code words are identical once relocated words
are masked. For every matched function that has unmatched twins this tool

  1. extracts the matched function's source (and the declarations it needs: structs, externs, prototypes) from
     decomp/src/<module>/<unit>.cpp or its generated part (module = onyx, ov000, ov001, ...; twins may sit in another module),
  2. renames its relocation targets to the twin's (matched by relocation offset) and the function itself to the twin's
     name (copied struct/class types get a per-twin suffix),
  3. appends every copy to the hand written file of its unit between '// twin of A -> B' / '// end twin B' markers,
     re-runs the generator (it drops generated functions that would clash with the new hand text), rebuilds, and removes
     the copies that do not match (up to three rounds).

usage: python tools/twins.py [--dry] [--only func_XXXXXXXX]
"""
import glob, os, re, struct, subprocess, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decomp_files

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
src = open("tools/cmpobj.py").read().replace("\nmain()\n", "\n")
cm = {"__file__": "tools/cmpobj.py"}
exec(compile(src, "cmpobj", "exec"), cm)
gsrc = open("tools/gen_trivial.py").read().split("\nmain()\n")[0]
gn = {"__file__": "tools/gen_trivial.py"}
exec(compile(gsrc, "gen_trivial", "exec"), gn)
reloc_names = gn["reloc_names"]

KEYWORDS = set("""void int char short long unsigned signed float double const static inline extern struct class union enum
typedef return if else for while do switch case break continue goto sizeof new delete virtual public private asm register
u8 u16 u32 true false operator this namespace template typename volatile""".split())
NL = chr(10)
MODS = os.environ.get("GEN_MODS", "onyx,ov000,ov001,ov002,ov003").split(",")


def extract_function(text, name):
    """-> (start, end) char range of the definition of `name` (with directly surrounding size pragmas), or None"""
    m = None
    for mm in re.finditer(r"(?m)^[A-Za-z_][^\n;{}]*\b%s\s*\(" % re.escape(name), text):
        j = text.find(")", mm.end())
        k = j + 1
        while k < len(text) and text[k] in " \t\r\n":
            k += 1
        if k < len(text) and text[k] == "{":
            m = mm
            break
    if not m:
        return None
    start = m.start()
    if text[start:].startswith("asm "):
        return None
    depth = 0
    i = text.index("{", m.end())
    while i < len(text):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                break
        i += 1
    end = i + 1
    pre = text.rfind(NL, 0, start - 1)
    prev_line = text[pre + 1:start].strip()
    if prev_line.startswith("#pragma optimize_for_size on"):
        start = pre + 1
        after = text[end:].lstrip(NL)
        if after.startswith("#pragma optimize_for_size reset"):
            end = end + (len(text[end:]) - len(after)) + len("#pragma optimize_for_size reset")
    return start, end


IDENT = re.compile(r"[A-Za-z_][A-Za-z_0-9]*")


def top_level_decls(text):
    """{identifier: chunk text} for struct/class definitions and unindented extern/prototype lines"""
    decls = {}
    lines = text.split(NL)
    i = 0
    while i < len(lines):
        ln = lines[i]
        s = ln.strip()
        m = re.match(r"(struct|class)\s+([A-Za-z_]\w*)\s*(?::[^{]*)?\{", s)
        if m:
            j, depth, buf = i, 0, []
            while j < len(lines):
                buf.append(lines[j])
                depth += lines[j].count("{") - lines[j].count("}")
                if depth <= 0 and "}" in lines[j]:
                    break
                j += 1
            decls.setdefault(m.group(2), NL.join(buf))
            i = j + 1
            continue
        mi = re.match(r"static\s+inline\s+[^({]*?\b([A-Za-z_]\w*)\s*\(", s)
        if mi and ln == ln.lstrip():
            j, depth, buf, started = i, 0, [], False
            while j < len(lines):
                buf.append(lines[j])
                depth += lines[j].count("{") - lines[j].count("}")
                if "{" in lines[j]:
                    started = True
                if started and depth <= 0:
                    break
                j += 1
            decls.setdefault(mi.group(1), NL.join(buf))
            i = j + 1
            continue
        if (s.endswith(";") and "{" not in s and not s.startswith(("//", "typedef", "return")) and ln == ln.lstrip()
                and "->" not in s and "=" not in s):
            n = None
            if "(" in s:
                mm = re.search(r"([A-Za-z_]\w*)\s*\(", s)
                n = mm.group(1) if mm else None
            elif s.startswith("extern"):
                mm = re.search(r"([A-Za-z_]\w*)\s*(\[[^\]]*\])?\s*;", s)
                n = mm.group(1) if mm else None
            if n:
                decls.setdefault(n, s)
        i += 1
    return decls


def idents(text):
    return {x for x in IDENT.findall(re.sub(r"//[^\n]*", "", text)) if x not in KEYWORDS}


def collect_support(text_f, fname, decls):
    need, seen = [], set()
    todo = [x for x in idents(text_f) if x != fname]
    while todo:
        x = todo.pop()
        if x in seen:
            continue
        seen.add(x)
        if x in decls:
            need.append((x, decls[x]))
            todo.extend(y for y in idents(decls[x]) if y not in seen and y != x)
    return need


def apply_rename(text, mapping):
    if not mapping:
        return text
    ph = {k: f"@@{n}@@" for n, k in enumerate(mapping)}
    pat = re.compile(r"\b(" + "|".join(re.escape(k) for k in sorted(mapping, key=len, reverse=True)) + r")\b")
    text = pat.sub(lambda m: ph[m.group(1)], text)
    for k, v in ph.items():
        text = text.replace(v, mapping[k])
    return text


def main():
    dry = "--dry" in sys.argv
    only = sys.argv[sys.argv.index("--only") + 1] if "--only" in sys.argv else None
    funcs = {}
    clusters = collections.defaultdict(list)
    for mod, t in [(m, t) for m in MODS for t in sorted(glob.glob(f"build/delinks/{m}/*.o"))]:
        unit = mod + "/" + os.path.basename(t)[:-2]
        r = cm["compare"](unit) or {}
        rl = reloc_names(t)
        for n, (c, mk) in cm["parse"](t).items():
            if len(c) % 4 or not n.startswith("func_"):
                continue
            w = list(struct.unpack("<%dI" % (len(c) // 4), c))
            for o, kind in mk.items():
                if o // 4 < len(w):
                    w[o // 4] = (w[o // 4] & 0xFF000000) if kind == "call" else 0
            rels = {o: rl.get(n, {}).get(o) for o in mk}
            funcs[(unit, n)] = dict(matched=r.get(n) == "match", relocs=rels, size=len(c))
            clusters[tuple(w)].append((unit, n))
    tasks = []
    for key, members in clusters.items():
        src_m = [m for m in members if funcs[m]["matched"]]
        twins = [m for m in members if not funcs[m]["matched"]]
        if src_m and twins:
            tasks.append((src_m, twins))
    print(f"{len(tasks)} clusters with a matched source and unmatched twins, {sum(len(t[1]) for t in tasks)} twins")
    done = failed = skipped = 0
    cache_text, cache_decls = {}, {}
    inserted = {}
    for src_m, twins in tasks:
        chosen = None
        for (su, sn) in src_m:
            if only and sn != only:
                continue
            tx = cache_text.setdefault(su, decomp_files.read_unit(su))
            rng = extract_function(tx, sn)
            if rng:
                chosen = (su, sn, tx, rng)
                break
        if not chosen:
            skipped += len(twins)
            continue
        su, sn, tx, (a, b) = chosen
        ftext = tx[a:b]
        decls = cache_decls.setdefault(su, top_level_decls(tx))
        support = collect_support(ftext, sn, decls)
        support.sort(key=lambda xd: tx.find(xd[1]))
        srel = funcs[(su, sn)]["relocs"]
        for (tu, tn) in twins:
            trel = funcs[(tu, tn)]["relocs"]
            mapping = {sn: tn}
            ok = True
            for o, old in srel.items():
                new = trel.get(o)
                if not old or not new:
                    continue
                if old in mapping and mapping[old] != new:
                    ok = False
                    break
                mapping[old] = new
            if not ok:
                skipped += 1
                continue
            sfx = "_" + tn[5:]
            tmap = dict(mapping)
            for x, d in support:
                if d.lstrip().startswith(("struct", "class", "static")):
                    tmap[x] = x + sfx
            body = apply_rename(ftext, tmap)
            above = decomp_files.read_hand(tu)
            existing = top_level_decls(above)
            # callees that the twin's unit already *defines* by hand: keep their definition, cast our first argument
            defined = {}
            for cn in set(mapping.values()) - {tn}:
                dm = re.search(r"(?m)^[A-Za-z_][^;{}]*\b" + re.escape(cn) + r"\s*\(\s*([A-Za-z_][\w ]*\*?\s*\**)\s*[A-Za-z_]\w*", above)
                if dm and re.search(r"\b" + re.escape(cn) + r"\s*\([^;{]*\)\s*\{", above):
                    defined[cn] = dm.group(1).strip()
            for cn, ptype in defined.items():
                if "*" in ptype:
                    body = re.sub(r"\b" + re.escape(cn) + r"\(([^,()]+)", lambda m: f"{cn}(({ptype}){m.group(1)}", body)
            for x, d in support:                       # the twin's unit declares this callee as returning int: cast the result
                nx = tmap.get(x, x)
                ours = d.strip()
                if nx in existing and ours.startswith("void *") and existing[nx].lstrip().startswith(("int ", "int\t")):
                    body = re.sub(r"= " + re.escape(nx) + r"\(", "= (void *)" + nx + "(", body)
            sup = [apply_rename(d, tmap) for x, d in support
                   if not (tmap.get(x, x) in existing and not d.lstrip().startswith(("struct", "class")))
                   and tmap.get(x, x) not in defined]
            protos = [x for x in sup if not re.match(r"\s*(struct|class|static)", x)]
            types = [x for x in sup if re.match(r"\s*(struct|class|static)", x)]
            block = f"// twin of {sn} -> {tn} (tools/twins.py)" + NL + NL.join(types) + NL
            block += 'extern "C" {' + NL + NL.join(dict.fromkeys(protos)) + NL + body + NL + "}" + NL
            block += f"// end twin {tn}" + NL
            if dry:
                done += 1
                continue
            decomp_files.write_hand(tu, above.rstrip(NL) + NL + NL + block)
            inserted[(tu, tn)] = True
    if dry:
        print(f"would insert {done}, skipped {skipped}")
        return

    def rebuild():
        subprocess.run([sys.executable, "tools/gen_trivial.py"], capture_output=True)
        for m in MODS:
            subprocess.run([sys.executable, "tools/mwbuild.py", m + "/"], capture_output=True)

    for rnd in range(3):
        rebuild()
        bad = []
        for (tu, tn) in list(inserted):
            res = cm["compare"](tu) or {}
            if res.get(tn) != "match":
                bad.append((tu, tn))
        if not bad or os.environ.get("TWIN_KEEP"):
            break
        for (tu, tn) in bad:
            tpath = decomp_files.src_path(tu)
            t = open(tpath).read()
            a = t.find(f"-> {tn} (tools/twins.py)")
            if a < 0:
                continue
            a = t.rfind("// twin of", 0, a + 1)
            marker = f"// end twin {tn}" + NL
            e = t.index(marker, a) + len(marker)
            open(tpath, "w").write(t[:a].rstrip(NL) + NL + NL + t[e:].lstrip(NL))
            del inserted[(tu, tn)]
            failed += 1
    rebuild()
    print(f"propagated {len(inserted)}, failed {failed}, skipped {skipped}")


main()

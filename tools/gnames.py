"""Names and struct layouts of the game: config/arm9/symbols.txt (+ itcm) merged with config/names/functions.txt and structs.txt.
Imported by disarm.py, ringnames.py and gen_structs.py. Run it directly to check the files."""
import os, re

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


def _path(*p): return os.path.join(ROOT, *p)


def load_names():
    """{address: name}, {address: struct name for r0}, {address: note}"""
    names, this, notes = {}, {}, {}
    for f in ("config/arm9/symbols.txt", "config/arm9/itcm/symbols.txt"):
        if not os.path.exists(_path(f)): continue
        for ln in open(_path(f)):
            m = re.match(r"(\S+) kind:function.*addr:0x([0-9a-f]+)", ln)
            if m: names[int(m.group(2), 16)] = m.group(1)
    fn = _path("config/names/functions.txt")
    if os.path.exists(fn):
        for ln in open(fn):
            ln = ln.rstrip("\n")
            if not ln.strip() or ln.lstrip().startswith("#"): continue
            body, _, note = ln.partition("#")
            parts = body.split()
            if len(parts) < 2: continue
            a = int(parts[0], 16); names[a] = parts[1]; notes[a] = note.strip()
            for p in parts[2:]:
                if p.startswith("this="): this[a] = p[5:]
    return names, this, notes


def load_structs():
    """{struct: {'vtable': int|None, 'fields': [(offset, type, name, note)]}}"""
    out, cur = {}, None
    fn = _path("config/names/structs.txt")
    if not os.path.exists(fn): return out
    for ln in open(fn):
        ln = ln.rstrip("\n")
        if not ln.strip() or ln.lstrip().startswith("#"): continue
        body, _, note = ln.partition("#")
        parts = body.split()
        if parts[0] == "struct":
            vt = None
            for p in parts[2:]:
                if p.startswith("vtable="): vt = int(p[7:], 16)
            cur = out.setdefault(parts[1], {"vtable": vt, "fields": []})
        elif cur is not None and len(parts) >= 3:
            cur["fields"].append((int(parts[0], 16), parts[1], parts[2], note.strip()))
    return out


def field_at(structs, struct, off):
    """the field whose range contains off, as 'name' or 'name+4'"""
    size = {"u8": 1, "u16": 2, "s32": 4, "u32": 4, "ptr": 4, "vec3": 12}
    for o, t, n, _ in structs.get(struct, {}).get("fields", []):
        s = size.get(t, 4)
        if t == "s32" and n.endswith("timer"): s = 28
        if o <= off < o + s: return n if off == o else "%s+%#x" % (n, off - o)
    return None


if __name__ == "__main__":
    names, this, notes = load_names(); structs = load_structs()
    print(len(names), "names,", len(this), "with a typed this,", {k: len(v["fields"]) for k, v in structs.items()}, "structs")

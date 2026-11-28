import struct, sys, os, glob
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decomp_files
root = decomp_files.compile_root()
arm9 = open(root + r"\extract\arm9\arm9.bin", "rb").read()

def ar_members(path):
    d = open(path, "rb").read()
    assert d[:8] == b"!<arch>\n"
    p = 8
    names_tab = b""
    while p < len(d):
        h = d[p:p+60]
        name = h[:16].decode("latin1").strip()
        size = int(h[48:58])
        body = d[p+60:p+60+size]
        p += 60 + size + (size & 1)
        if name == "//":
            names_tab = body; continue
        if name in ("/", ""): continue
        if name.startswith("/") and name[1:].isdigit():
            o = int(name[1:]); name = names_tab[o:names_tab.index(b"\n", o)].decode("latin1").rstrip("/")
        yield name.rstrip("/"), body

def elf_text(b):
    if b[:4] != b"\x7fELF": return None
    shoff, = struct.unpack_from("<I", b, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x2E)
    secs = []
    for i in range(shnum):
        sh = struct.unpack_from("<IIIIIIIIII", b, shoff + i*shentsize)
        secs.append(sh)
    stro = secs[shstrndx][4]
    out = {}
    for sh in secs:
        n = b[stro+sh[0]: b.index(b"\0", stro+sh[0])].decode()
        if sh[1] == 1 and (sh[2] & 4):  # PROGBITS exec
            out[n] = b[sh[4]:sh[4]+sh[5]]
    return out

if __name__ == "__main__":
    libdir = root + r"\tools\nitrosdk_extract\lib\ARM9-TS\Release"
    W = 32
    for lib in sorted(glob.glob(libdir + r"\*.a")):
        tot = hit = 0; objs = 0; objhit = 0
        for name, body in ar_members(lib):
            t = elf_text(body)
            if not t: continue
            data = b"".join(t.values())
            if len(data) < 64: continue
            objs += 1
            h = 0; n = 0
            for off in range(0, len(data) - W, 4):
                n += 1
                if data[off:off+W] in arm9: h += 1
            tot += n; hit += h
            if n and h / n > 0.5: objhit += 1
        if tot:
            print(f"{os.path.basename(lib):28s} objs {objs:4d}  objs>50%: {objhit:4d}  windows {hit}/{tot} ({100*hit/tot:.1f}%)")

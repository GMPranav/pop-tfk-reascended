"""Neural bake of what the game captured while running (PC_CAPTURE=1 or CaptureMisses=1 in config.ini):
  game/data/capture/tex/<fmt>_<w>x<h>_<crc>_<palcrc>_<o>.png (+ .pal)  ->  appended to the neural pack game/data/textures_hd/tex.pack.hd
  game/data/capture/sprites/<hash>.png                                  ->  game/data/textures_hd/sprites/<hash>.png
Run with the venv that has torch + CUDA:  tools/venv/Scripts/python.exe -I tools/bake_captured.py --model <weights.pth> [--limit N]
Already baked images are skipped, so it can be run after every play session (the coverage grows with what has been played).
For colour-0-opaque palette textures (o = 1) the entry is written without alpha; the runtime only uses such entries for textures drawn opaque."""
import os, struct, sys
import cv2, numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.append(os.path.join(ROOT, "tools"))                        # appended, not inserted: tools/ must not shadow the stdlib
from bake_hd2d_anime_esrgan import upscale_image                     # loads the model (RealESRGAN_x4plus_anime_6B)

CAP = os.path.join(ROOT, "game", "data", "capture")
TEX_HD = os.path.join(ROOT, "game", "data", "textures_hd", "tex.pack.hd")
SPR_OUT = os.path.join(ROOT, "game", "data", "textures_hd", "sprites")
TEX_MAGIC = 0x54564b54
limit = int(sys.argv[sys.argv.index("--limit") + 1]) if "--limit" in sys.argv else 1 << 30


def bake_sprites():
    d = os.path.join(CAP, "sprites"); os.makedirs(SPR_OUT, exist_ok=True)
    if not os.path.isdir(d): return 0
    n = 0
    for fn in sorted(os.listdir(d)):
        if not fn.endswith(".png") or os.path.exists(os.path.join(SPR_OUT, fn)) or n >= limit: continue
        im = cv2.imread(os.path.join(d, fn), cv2.IMREAD_UNCHANGED)
        if im is None: continue
        cv2.imwrite(os.path.join(SPR_OUT, fn), upscale_image(im)); n += 1
        print("  sprite", fn, im.shape[1], "x", im.shape[0])
    return n


def bake_textures():
    d = os.path.join(CAP, "tex")
    if not os.path.isdir(d): return 0
    os.makedirs(os.path.dirname(TEX_HD), exist_ok=True)
    raw = open(TEX_HD, "rb").read() if os.path.exists(TEX_HD) else struct.pack("<4I", TEX_MAGIC, 1, 0, 16)
    magic, ver, cnt, size = struct.unpack("<4I", raw[:16]); assert magic == TEX_MAGIC and ver == 1
    ents = [raw[16 + i * 532:16 + (i + 1) * 532] for i in range(cnt)]
    pix = raw[16 + cnt * 532:]
    have = set()
    for e in ents:
        crc, off, w, h, fmt, S, flags, pad, pl = struct.unpack("<IIHHBBBBH", e[:18])
        have.add((crc, fmt, w, h, e[18:18 + pl], flags & 1))
    new_ents, new_pix, off = [], [], len(raw) - 16 - cnt * 532          # offset inside the pixel area
    added = 0
    for fn in sorted(os.listdir(d)):
        if not fn.endswith(".png") or added >= limit: continue
        fmt_s, size_s, crc_s, pc_s, o_s = fn[:-4].split("_")
        fmt = int(fmt_s); w, h = (int(x) for x in size_s.split("x")); crc = int(crc_s, 16); opaque = int(o_s)
        pal = open(os.path.join(d, fn[:-4] + ".pal"), "rb").read()
        im = cv2.imdecode(np.fromfile(os.path.join(d, fn), dtype=np.uint8), cv2.IMREAD_UNCHANGED)
        if im is None: continue
        if opaque: im = im[:, :, :3]
        hd = upscale_image(im) if im.shape[2] == 4 else upscale_image(im)
        S = 2 if (w > 64 or h > 64) else 4
        if hd.shape[1] != w * S or hd.shape[0] != h * S: hd = cv2.resize(hd, (w * S, h * S), interpolation=cv2.INTER_LANCZOS4)
        alpha = hd.shape[2] == 4 and not opaque and bool(np.any(hd[:, :, 3] < 254))
        key = (crc, fmt, w, h, pal, 1 if alpha else 0)
        if key in have: continue
        have.add(key)
        px = (cv2.cvtColor(hd, cv2.COLOR_BGRA2RGBA) if alpha else cv2.cvtColor(hd[:, :, :3], cv2.COLOR_BGR2RGB)).tobytes()
        head = struct.pack("<IIHHBBBBH", crc, 0, w, h, fmt, S, 1 if alpha else 0, 0, len(pal)) + pal.ljust(512, b"\0") + b"\0\0"
        new_ents.append((head, off)); new_pix.append(px); off += len(px); added += 1
        print("  texture", fn, "->", w * S, "x", h * S, "alpha" if alpha else "opaque")
    if not added: return 0
    total = cnt + added; base = 16 + total * 532
    out = [struct.pack("<4I", TEX_MAGIC, 1, total, 0)]
    for e in ents:
        crc, off0 = struct.unpack("<II", e[:8]); out.append(struct.pack("<II", crc, off0 + added * 532) + e[8:])      # old pixels move behind the larger table
    for head, o in new_ents: out.append(head[:4] + struct.pack("<I", base + o) + head[8:])
    out.append(pix); out.extend(new_pix)
    blob = b"".join(out); blob = blob[:12] + struct.pack("<I", len(blob)) + blob[16:]
    tmp = TEX_HD + ".tmp"; open(tmp, "wb").write(blob); os.replace(tmp, TEX_HD)
    return added


if __name__ == "__main__":
    a = bake_sprites(); b = bake_textures()
    print(f"baked {a} sprites and {b} textures")

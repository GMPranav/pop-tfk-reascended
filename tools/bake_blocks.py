"""Neural bake of the 2D background blocks the game had to make by algorithm at run time (level backdrops: sky, mountains, dunes, palms ...).
  game/data/capture/blocks_<N>x.bin  (written while playing with CaptureMisses=1 / PC_CAPTURE=1; per block: key u64, N u32, 40x40 ARGB = the 16x16 block with 12 pixels of context)
  ->  appended to the neural pack game/data/hd2d/blocks_<N>x.pack.hd under the same keys (the game looks blocks up by that key and prefers the pack to the
  files it writes itself: blocks_<N>x.hd and blocks_<N>x.user.hd).
Run with the venv that has torch + CUDA:  tools/venv/Scripts/python.exe -I tools/bake_blocks.py [N] --model <weights.pth> [--limit K] [--keep]
Every block goes through RealESRGAN x4 anime 6B with its context, is brought to N times the size (area average) and the middle 16x16 block is stored. Blocks already in the baked file are skipped,
so it can be run after every play session; the capture file is emptied afterwards unless --keep is given."""
import os, struct, sys
import cv2, numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.append(os.path.join(ROOT, "tools"))                        # appended, not inserted: tools/ must not shadow the stdlib
from bake_hd2d_anime_esrgan import upscale_image                     # loads the model (RealESRGAN_x4plus_anime_6B)

BLK, CTX = 16, 12
CPAT = BLK + 2 * CTX
MAGIC = 0x44324654


def read_baked(path, N):
    ents = {}
    if not os.path.exists(path): return ents
    d = open(path, "rb").read()
    magic, ver, n, cnt = struct.unpack("<4I", d[:16]); assert magic == MAGIC and n == N, (hex(magic), n)
    p = 16 if ver == 1 else 20; blk = BLK * N * BLK * N * 4
    for _ in range(cnt):
        key = struct.unpack("<Q", d[p:p + 8])[0]; ents[key] = d[p + 8:p + 8 + blk]; p += 8 + blk
    return ents


def main():
    a = sys.argv[1:]; N = int(a[0]) if a and a[0].isdigit() else 2
    limit = int(a[a.index("--limit") + 1]) if "--limit" in a else 1 << 30
    cap = os.path.join(ROOT, "game", "data", "capture", "blocks_%dx.bin" % N)
    out = os.path.join(ROOT, "game", "data", "hd2d", "blocks_%dx.pack.hd" % N)
    if not os.path.exists(cap): print("nothing captured:", cap); return
    raw = open(cap, "rb").read(); rec = 12 + CPAT * CPAT * 4
    todo = {}
    for i in range(len(raw) // rec):
        key, n = struct.unpack("<QI", raw[i * rec:i * rec + 12])
        if n == N and key not in todo: todo[key] = raw[i * rec + 12:(i + 1) * rec]
    baked = read_baked(out, N); new = {k: v for k, v in todo.items() if k not in baked}
    print("captured %d distinct blocks, %d already baked, %d to bake" % (len(todo), len(todo) - len(new), len(new)))
    done = 0
    for key, px in list(new.items())[:limit]:
        bgra = np.frombuffer(px, dtype=np.uint8).reshape(CPAT, CPAT, 4).copy()      # B G R A
        a_ch = bgra[:, :, 3]; opaque = a_ch >= 128
        if opaque.any():                                                            # the same two edge-preserving passes as the texture remaster: they remove the DS dithering, not the edges
            bgr = bgra[:, :, :3]
            for _ in range(2): bgr = cv2.bilateralFilter(bgr, 5, 20, 3)
            bgra[:, :, :3] = np.where(opaque[:, :, None], bgr, bgra[:, :, :3])
        bgra[:, :, 3] = np.where(opaque, 255, 0)                                    # the layer renderer only knows 0 and 255
        hr = upscale_image(bgra)                                                    # 4x, BGRA
        hr = cv2.resize(hr, (CPAT * N, CPAT * N), interpolation=cv2.INTER_AREA)
        blk = hr[CTX * N:(CTX + BLK) * N, CTX * N:(CTX + BLK) * N]
        if not (a_ch[CTX:CTX + BLK, CTX:CTX + BLK] > 0).any(): continue
        if (a_ch[CTX:CTX + BLK, CTX:CTX + BLK] == 255).all(): blk = blk.copy(); blk[:, :, 3] = 255
        baked[key] = blk.tobytes(); done += 1
        if done % 100 == 0: print("  baked", done)
    if done:
        if not os.path.exists(out + ".bak"): os.replace(out, out + ".bak") if os.path.exists(out) else None
        tmp = out + ".tmp"
        with open(tmp, "wb") as f:
            f.write(struct.pack("<4I", MAGIC, 1, N, len(baked)))
            for k, v in baked.items(): f.write(struct.pack("<Q", k)); f.write(v)
        os.replace(tmp, out)
    print("baked %d blocks into %s (%d blocks in total)" % (done, out, len(baked)))
    if done and "--keep" not in a and limit >= len(new): os.remove(cap)


if __name__ == "__main__": main()

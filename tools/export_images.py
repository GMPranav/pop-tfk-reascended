"""Exports the game's graphics as PNG files into extracted/images/ (needs Pillow; reads game/data after extraction).
  bitmaps/            2d/bitmap/*       full-screen 256x192 pictures (story art, logos) + bitmaps_4x/ (Lanczos 4x)
  backgrounds/        menu / map screens assembled from playfield + tilekit (256x256 maps), + backgrounds_4x/
  textures_3d/        every 3D texture at its native size (alpha kept)
  textures_3d_hd/     the same textures as built by the texture remaster (data/textures_hd/tex.pack.hd or tex.hd), 2x-4x
usage: python tools/export_images.py [game_dir] [out_dir]"""
import os, struct, sys
from PIL import Image

GAME = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'game')
OUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), '..', 'extracted', 'images')
FILES = os.path.join(GAME, 'data', 'files')


def lz10(d, off):
    size = d[off + 1] | d[off + 2] << 8 | d[off + 3] << 16
    p = off + 4; out = bytearray()
    g = lambda i: d[i] if i < len(d) else 0
    while len(out) < size:
        fl = g(p); p += 1
        for i in range(8):
            if len(out) >= size: break
            if fl & (0x80 >> i):
                b0, b1 = g(p), g(p + 1); p += 2
                ln = (b0 >> 4) + 3; disp = ((b0 & 15) << 8 | b1) + 1
                for _ in range(ln): out.append(out[-disp])
            else:
                out.append(g(p)); p += 1
    return bytes(out[:size]), p


def rd(rel):
    with open(os.path.join(FILES, rel), 'rb') as f: return f.read()


def palette(rel):
    d = rd(rel); n = struct.unpack('<I', d[4:8])[0]
    return [struct.unpack('<H', d[8 + i * 2:10 + i * 2])[0] for i in range(min(n // 2, (len(d) - 8) // 2))]


def rgb(c):
    r, g, b = c & 31, (c >> 5) & 31, (c >> 10) & 31
    r, g, b = r << 3, g << 3, b << 3
    return (r | r >> 5, g | g >> 5, b | b >> 5)


def save(img, folder, name, scale4=False):
    path = os.path.join(OUT, folder, name + '.png'); os.makedirs(os.path.dirname(path), exist_ok=True)
    img.save(path)
    if scale4:
        p4 = os.path.join(OUT, folder + '_4x', name + '.png'); os.makedirs(os.path.dirname(p4), exist_ok=True)
        img.resize((img.width * 4, img.height * 4), Image.LANCZOS).save(p4)


def bitmaps():
    n = 0; root = os.path.join(FILES, '2d', 'bitmap')
    for dp, _, fs in os.walk(root):
        for name in sorted(fs):
            d = open(os.path.join(dp, name), 'rb').read()
            if d[:4] != b' PMB': continue
            px, end = lz10(d, 8)
            pl = palette(d[end + 4:end + 4 + struct.unpack('<I', d[end:end + 4])[0]].decode())
            im = Image.new('RGB', (256, 192))
            im.putdata([rgb(pl[v]) if v < len(pl) else (0, 0, 0) for v in px])
            save(im, 'bitmaps', os.path.relpath(os.path.join(dp, name), root).replace(os.sep, '__'), True); n += 1
    return n


def backgrounds():
    n = 0
    for sub in ('menu', 'menupause', 'map2d'):
        base = os.path.join(FILES, '2d', 'playfield', sub)
        if not os.path.isdir(base): continue
        for name in sorted(os.listdir(base)):
            if not os.path.isfile(os.path.join(base, name)): continue
            d = rd('2d/playfield/%s/%s' % (sub, name))
            if d[:4] != b'VNFP': continue
            kl = struct.unpack('<I', d[8:12])[0]; kit = rd(d[12:12 + kl].decode())
            if kit[:4] != b'VNKT': continue
            nt = kit[6] | kit[7] << 8; pl = struct.unpack('<I', kit[13:17])[0]
            pal = palette(kit[17:17 + pl].decode())
            tiles, _ = lz10(kit, 17 + pl + 4)
            k = 0
            for i in range(12 + kl, len(d) - 8):
                if d[i:i + 4] == b'\x10\x00\x08\x00':
                    m, _ = lz10(d, i)
                    im = Image.new('RGBA', (256, 256), (0, 0, 0, 0)); px = im.load()
                    for cy in range(32):
                        for cx in range(32):
                            e = struct.unpack('<H', m[(cy * 32 + cx) * 2:(cy * 32 + cx) * 2 + 2])[0]
                            slot = e & 0x3ff
                            t = slot - 512 if 512 <= slot < 960 else slot + 447 if 1 <= slot < 512 else -1
                            if not 0 <= t < nt: continue
                            for ty in range(8):
                                for tx in range(8):
                                    sx = 7 - tx if e & 0x400 else tx; sy = 7 - ty if e & 0x800 else ty
                                    v = tiles[t * 64 + sy * 8 + sx]
                                    if v: px[cx * 8 + tx, cy * 8 + ty] = rgb(pal[v] if v < len(pal) else 0) + (255,)
                    k += 1
                    save(im, 'backgrounds', '%s_%s_layer%d' % (sub, os.path.splitext(name)[0], k), True); n += 1
    return n


def textures():
    n = 0
    tex_hd = os.path.join(GAME, 'data', 'textures_hd', 'tex.pack.hd')      # the neural pack, else the remaster step's own file
    if not os.path.exists(tex_hd): tex_hd = os.path.join(GAME, 'data', 'textures_hd', 'tex.hd')
    hd = {}
    if os.path.exists(tex_hd):
        d = open(tex_hd, 'rb').read(); cnt = struct.unpack('<I', d[8:12])[0]
        for i in range(cnt):
            o = 16 + i * 532
            crc, off, w, h, fmt, S, fl = struct.unpack('<IIHHBBB', d[o:o + 15]); pl = struct.unpack('<H', d[o + 16:o + 18])[0]
            ch = 4 if fl & 1 else 3
            hd[(crc, d[o + 18:o + 18 + pl])] = Image.frombytes('RGBA' if ch == 4 else 'RGB', (w * S, h * S), d[off:off + w * S * h * S * ch])
    import zlib
    root = os.path.join(FILES, '3d', 'texture')
    for dp, _, fs in os.walk(root):
        for f in sorted(fs):
            if f.endswith('_ttexel') or f.endswith('_texel'): continue
            full = os.path.join(dp, f)
            d = open(full, 'rb').read()
            if d[:4] != b'TXET': continue
            l1 = struct.unpack('<I', d[4:8])[0]; tp = d[8:8 + l1].decode('latin1'); o = 8 + l1
            l2 = struct.unpack('<I', d[o:o + 4])[0]; pp = d[o + 4:o + 4 + l2].decode('latin1')
            try: t = rd(tp); p = rd(pp)
            except OSError: continue
            if t[:4] != b'LXET': continue
            fmt, w, h = struct.unpack('<IHH', t[-8:]); raw = t[8:-8]
            bpt = {2: 2, 3: 4, 4: 8, 1: 8, 6: 8}.get(fmt)
            if not bpt: continue
            pb = struct.unpack('<I', p[4:8])[0]; pal = p[8:8 + pb]
            col = [rgb(struct.unpack('<H', pal[i * 2:i * 2 + 2])[0]) for i in range(len(pal) // 2)]
            im = Image.new('RGBA', (w, h)); px = im.load()
            for i in range(w * h):
                if fmt == 1: b = raw[i]; idx = b & 31; a = (b >> 5) * 255 // 7
                elif fmt == 6: b = raw[i]; idx = b & 7; a = (b >> 3) * 255 // 31
                elif fmt == 2: idx = (raw[i >> 2] >> ((i & 3) * 2)) & 3; a = 255 if idx else 0
                elif fmt == 3: idx = (raw[i >> 1] >> 4) if i & 1 else raw[i >> 1] & 15; a = 255 if idx else 0
                else: idx = raw[i]; a = 255 if idx else 0
                c = col[idx] if idx < len(col) else (0, 0, 0)
                px[i % w, i // w] = c + (a,)
            name = os.path.relpath(full, root).replace(os.sep, '__')
            save(im, 'textures_3d', name)
            n += 1
            # CRC32 of the raw texel bytes, palette compared by content (the same key as the engine)
            crc = 0xffffffff
            for b in raw[:w * h * bpt // 8]:
                crc ^= b
                for _ in range(8): crc = (crc >> 1) ^ (0xedb88320 if crc & 1 else 0)
            key = (crc ^ 0xffffffff, pal[:min(len(pal), {2: 8, 3: 32, 4: 512, 1: 64, 6: 16}[fmt])])
            if key in hd: save(hd[key], 'textures_3d_hd', name)
    return n


def contact_sheet(folder, cols=6, cell=(256, 192)):
    """one overview picture per folder so the files can be browsed quickly"""
    from PIL import ImageDraw
    d = os.path.join(OUT, folder); names = sorted(os.listdir(d))
    rows = (len(names) + cols - 1) // cols
    sheet = Image.new('RGB', (cols * cell[0], rows * (cell[1] + 14)), (40, 40, 40)); dr = ImageDraw.Draw(sheet)
    for i, n in enumerate(names):
        im = Image.open(os.path.join(d, n)).convert('RGBA'); im.thumbnail(cell)
        x, y = (i % cols) * cell[0], (i // cols) * (cell[1] + 14)
        sheet.paste(im, (x, y), im); dr.text((x + 2, y + cell[1]), n[:38], fill=(230, 230, 230))
    sheet.save(os.path.join(OUT, folder + '_overview.png'))


if __name__ == '__main__':
    print('bitmaps:', bitmaps()); print('backgrounds:', backgrounds()); print('3D textures:', textures())
    contact_sheet('bitmaps'); contact_sheet('backgrounds', 6, (256, 256))
    print('written to', os.path.abspath(OUT))


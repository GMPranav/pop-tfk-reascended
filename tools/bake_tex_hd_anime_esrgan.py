import os
import struct
import cv2
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FILES_ROOT = os.path.join(ROOT, "game", "data", "files")
ANIME_DIR = os.path.join(ROOT, "extracted", "images", "anime_esrgan_3d")
OUT_HD = os.path.join(ROOT, "game", "data", "textures_hd", "tex.pack.hd")

TEX_MAGIC = 0x54564b54

def pal_entries(fmt):
    return 4 if fmt == 2 else 16 if fmt == 3 else 256 if fmt == 4 else 32 if fmt == 1 else 8 if fmt == 6 else 0

def bits_per_texel(fmt):
    return 2 if fmt == 2 else 4 if fmt == 3 else 8 if (fmt == 1 or fmt == 4 or fmt == 6) else 0

def crc_bytes(b):
    crc = 0xffffffff
    for x in b:
        crc ^= x
        for _ in range(8):
            crc = (crc >> 1) ^ (0xedb88320 if crc & 1 else 0)
    return crc ^ 0xffffffff

def main():
    print("Scanning 3D textures in", FILES_ROOT, "...")
    tex_dir = os.path.join(FILES_ROOT, '3d', 'texture')

    distinct_jobs = []
    seen = set()

    for dp, _, files in os.walk(tex_dir):
        for f in files:
            full = os.path.join(dp, f)
            d = open(full, 'rb').read()
            if len(d) <= 16 or d[:4] != b'TXET': continue
            l1 = struct.unpack('<I', d[4:8])[0]; o = 8 + l1
            if o + 4 > len(d): continue
            l2 = struct.unpack('<I', d[o:o + 4])[0]
            if 8 + l1 > len(d) or o + 4 + l2 > len(d) or l1 >= 400 or l2 >= 400: continue
            tp = d[8:8 + l1].decode('latin1')
            pp = d[o + 4:o + 4 + l2].decode('latin1')
            try:
                t = open(os.path.join(FILES_ROOT, tp), 'rb').read()
                p = open(os.path.join(FILES_ROOT, pp), 'rb').read()
            except OSError:
                continue
            if len(t) <= 16 or len(p) <= 8 or t[:4] != b'LXET' or p[:4] != b'TTLP': continue
            fmt, w, h = struct.unpack('<IHH', t[-8:])
            bpt = bits_per_texel(fmt)
            if not bpt: continue
            rawn = w * h * bpt // 8
            raw = t[8:8 + rawn]
            if 8 + rawn > len(t) - 8: continue
            palbytes = struct.unpack('<I', p[4:8])[0]
            if palbytes > len(p) - 8: palbytes = len(p) - 8
            npal = pal_entries(fmt)
            if not (w >= 8 and h >= 8 and w <= 1024 and h <= 1024 and palbytes >= 2): continue
            usepal = min(palbytes, npal * 2)
            crc = crc_bytes(raw)
            pal_content = p[8:8 + usepal]
            key = (crc, usepal, pal_content)
            if key in seen:
                continue
            seen.add(key)

            name = os.path.relpath(full, tex_dir).replace(os.sep, '__') + '.png'
            scale = 2 if (w > 64 or h > 64) else 4
            distinct_jobs.append({
                'crc': crc,
                'w': w,
                'h': h,
                'fmt': fmt,
                'S': scale,
                'usepal': usepal,
                'pal': pal_content,
                'name': name
            })

    print(f"Found {len(distinct_jobs)} distinct 3D textures.")

    entries_out = []
    pixels_out = []
    header_size = 16
    ents_table_size = len(distinct_jobs) * 532
    current_off = header_size + ents_table_size

    for idx, job in enumerate(distinct_jobs):
        w = job['w']
        h = job['h']
        S = job['S']
        crc = job['crc']
        fmt = job['fmt']
        usepal = job['usepal']
        pal = job['pal']
        name = job['name']

        img_path = os.path.join(ANIME_DIR, name)
        if not os.path.exists(img_path):
            candidates = [p for p in os.listdir(ANIME_DIR) if p.startswith(name[:30])]
            if candidates:
                img_path = os.path.join(ANIME_DIR, candidates[0])
            else:
                print(f"Warning: {name} not found in anime_esrgan_3d!")
                continue

        data = np.fromfile(img_path, dtype=np.uint8)
        im = cv2.imdecode(data, cv2.IMREAD_UNCHANGED)
        if im is None:
            print(f"Failed to decode {img_path}")
            continue

        target_w = w * S
        target_h = h * S

        if im.shape[1] != target_w or im.shape[0] != target_h:
            im = cv2.resize(im, (target_w, target_h), interpolation=cv2.INTER_LANCZOS4)

        has_alpha = False
        if len(im.shape) > 2 and im.shape[2] == 4:
            alpha = im[:, :, 3]
            if np.any(alpha < 254):
                has_alpha = True

        flags = 1 if has_alpha else 0

        if has_alpha:
            rgba = cv2.cvtColor(im, cv2.COLOR_BGRA2RGBA)
            px_bytes = rgba.tobytes()
        else:
            bgr = im[:, :, :3] if len(im.shape) > 2 else cv2.cvtColor(im, cv2.COLOR_GRAY2BGR)
            rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
            px_bytes = rgb.tobytes()

        # Build 532 byte TEnt
        # <IIHHBBBBH = 18 bytes: crc, off, w, h, fmt, S, flags, pad, pal_len
        ent_head = struct.pack('<IIHHBBBBH', crc, current_off, w, h, fmt, S, flags, 0, usepal)
        # 512 bytes pal + 2 bytes struct alignment padding
        pal_padded = pal.ljust(512, b'\x00')
        ent_full = ent_head + pal_padded + b'\x00\x00'
        assert len(ent_full) == 532

        entries_out.append(ent_full)
        pixels_out.append(px_bytes)

        current_off += len(px_bytes)

        if (idx + 1) % 100 == 0 or (idx + 1) == len(distinct_jobs):
            print(f"  Packed {idx + 1}/{len(distinct_jobs)} textures ({current_off / 1024 / 1024:.1f} MB)...")

    temp_out = OUT_HD + ".tmp"
    with open(temp_out, 'wb') as f:
        hdr = struct.pack('<IIII', TEX_MAGIC, 1, len(entries_out), current_off)
        f.write(hdr)
        for ent in entries_out:
            f.write(ent)
        for px in pixels_out:
            f.write(px)

    os.replace(temp_out, OUT_HD)
    print(f"\nSUCCESS! Rebuilt {OUT_HD} completely with RealESRGAN_x4plus_anime_6B:")
    print(f"  Total textures: {len(entries_out)}")
    print(f"  File size: {current_off / 1024 / 1024:.2f} MB")

if __name__ == "__main__":
    main()

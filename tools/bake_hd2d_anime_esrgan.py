import os
import sys
import struct
import cv2
import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FILES_ROOT = os.path.join(ROOT, "game", "data", "files")
OUT_HD2D = os.path.join(ROOT, "game", "data", "hd2d")

def model_argument():
    """--model <file>: the RealESRGAN_x4plus_anime_6B.pth weights (taken out of sys.argv, so that the scripts importing
    this one keep their own arguments)"""
    if "--model" not in sys.argv[:-1]:
        sys.exit("give the RealESRGAN_x4plus_anime_6B.pth weights with --model <file>")
    i = sys.argv.index("--model")
    path = sys.argv[i + 1]
    del sys.argv[i:i + 2]
    return path


MODEL_PATH = model_argument()

BLK = 16
MARGIN = 4
PATCH = BLK + 2 * MARGIN # 24
MG = 20
LW = 256 + 2 * MG # 296
CACHE_MAGIC = 0x44324654
CACHE_VER = 1

# ----------------- RealESRGAN Anime 6B Model -----------------
class ResidualDenseBlock(nn.Module):
    def __init__(self, num_feat=64, num_grow_ch=32):
        super().__init__()
        self.conv1 = nn.Conv2d(num_feat, num_grow_ch, 3, 1, 1)
        self.conv2 = nn.Conv2d(num_feat + num_grow_ch, num_grow_ch, 3, 1, 1)
        self.conv3 = nn.Conv2d(num_feat + 2 * num_grow_ch, num_grow_ch, 3, 1, 1)
        self.conv4 = nn.Conv2d(num_feat + 3 * num_grow_ch, num_grow_ch, 3, 1, 1)
        self.conv5 = nn.Conv2d(num_feat + 4 * num_grow_ch, num_feat, 3, 1, 1)
        self.lrelu = nn.LeakyReLU(negative_slope=0.2, inplace=True)

    def forward(self, x):
        x1 = self.lrelu(self.conv1(x))
        x2 = self.lrelu(self.conv2(torch.cat((x, x1), 1)))
        x3 = self.lrelu(self.conv3(torch.cat((x, x1, x2), 1)))
        x4 = self.lrelu(self.conv4(torch.cat((x, x1, x2, x3), 1)))
        x5 = self.conv5(torch.cat((x, x1, x2, x3, x4), 1))
        return x5 * 0.2 + x

class RRDB(nn.Module):
    def __init__(self, num_feat=64, num_grow_ch=32):
        super().__init__()
        self.rdb1 = ResidualDenseBlock(num_feat, num_grow_ch)
        self.rdb2 = ResidualDenseBlock(num_feat, num_grow_ch)
        self.rdb3 = ResidualDenseBlock(num_feat, num_grow_ch)

    def forward(self, x):
        out = self.rdb1(x)
        out = self.rdb2(out)
        out = self.rdb3(out)
        return out * 0.2 + x

class RRDBNet(nn.Module):
    def __init__(self, num_in_ch=3, num_out_ch=3, scale=4, num_feat=64, num_block=6, num_grow_ch=32):
        super().__init__()
        self.scale = scale
        self.conv_first = nn.Conv2d(num_in_ch, num_feat, 3, 1, 1)
        self.body = nn.Sequential(*[RRDB(num_feat, num_grow_ch) for _ in range(num_block)])
        self.conv_body = nn.Conv2d(num_feat, num_feat, 3, 1, 1)
        self.conv_up1 = nn.Conv2d(num_feat, num_feat, 3, 1, 1)
        self.conv_up2 = nn.Conv2d(num_feat, num_feat, 3, 1, 1)
        self.conv_hr = nn.Conv2d(num_feat, num_feat, 3, 1, 1)
        self.conv_last = nn.Conv2d(num_feat, num_out_ch, 3, 1, 1)
        self.lrelu = nn.LeakyReLU(negative_slope=0.2, inplace=True)

    def forward(self, x):
        feat = self.conv_first(x)
        body_feat = self.conv_body(self.body(feat))
        feat = feat + body_feat
        feat = self.lrelu(self.conv_up1(F.interpolate(feat, scale_factor=2, mode='nearest')))
        feat = self.lrelu(self.conv_up2(F.interpolate(feat, scale_factor=2, mode='nearest')))
        out = self.conv_last(self.lrelu(self.conv_hr(feat)))
        return out

device = torch.device('cuda' if torch.cuda.is_available() else 'cpu')
print(f"Loading RealESRGAN_x4plus_anime_6B on {device}...")
model = RRDBNet(num_in_ch=3, num_out_ch=3, scale=4, num_feat=64, num_block=6, num_grow_ch=32).to(device)
ckpt = torch.load(MODEL_PATH, map_location=device)
model.load_state_dict(ckpt['params_ema'] if 'params_ema' in ckpt else ckpt)
model.eval()

@torch.no_grad()
def upscale_image(im):
    # im is BGRA or BGR uint8
    has_alpha = (len(im.shape) > 2 and im.shape[2] == 4)
    if has_alpha:
        bgr = im[:, :, :3]
        alpha = im[:, :, 3]
        mask_trans = (alpha == 0).astype(np.uint8)
        if np.any(mask_trans) and not np.all(mask_trans):
            bgr_clean = cv2.inpaint(bgr, mask_trans, 3, cv2.INPAINT_TELEA)
        else:
            bgr_clean = bgr

        t_rgb = torch.from_numpy(bgr_clean).permute(2, 0, 1).unsqueeze(0).float().to(device) / 255.0
        out_rgb = model(t_rgb).squeeze(0).permute(1, 2, 0).cpu().numpy()
        out_rgb = np.clip(out_rgb * 255.0, 0, 255).astype(np.uint8)

        a3 = np.dstack([alpha, alpha, alpha])
        t_a = torch.from_numpy(a3).permute(2, 0, 1).unsqueeze(0).float().to(device) / 255.0
        out_a = model(t_a).squeeze(0).permute(1, 2, 0).cpu().numpy()[:, :, 0]
        out_a = np.clip(out_a * 255.0, 0, 255).astype(np.uint8)

        return np.dstack([out_rgb, out_a])
    else:
        bgr = im[:, :, :3] if len(im.shape) > 2 else cv2.cvtColor(im, cv2.COLOR_GRAY2BGR)
        t_rgb = torch.from_numpy(bgr).permute(2, 0, 1).unsqueeze(0).float().to(device) / 255.0
        out_rgb = model(t_rgb).squeeze(0).permute(1, 2, 0).cpu().numpy()
        out_rgb = np.clip(out_rgb * 255.0, 0, 255).astype(np.uint8)
        # add opaque alpha
        alpha = np.full((out_rgb.shape[0], out_rgb.shape[1], 1), 255, dtype=np.uint8)
        return np.dstack([out_rgb, alpha])

# ----------------- Nintendo DS Decoders & Hasher -----------------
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

def rgb555(c):
    r = (c & 31) << 3; g = ((c >> 5) & 31) << 3; b = ((c >> 10) & 31) << 3
    return 0xff000000 | ((r | (r >> 5)) << 16) | ((g | (g >> 5)) << 8) | (b | (b >> 5))

def hash_patch(p, scale):
    h = (0x9e3779b97f4a7c15 ^ scale) & 0xffffffffffffffff
    mul = 0xff51afd7ed558ccd; mask = 0xffffffffffffffff
    for c in p:
        h = (h ^ (c & 0xffffffff)) & mask
        h = (h * mul) & mask
        h = (h ^ (h >> 32)) & mask
    return h if h else 1

def bake_blocks(scale=2):
    print(f"\n==========================================")
    print(f"Baking blocks_{scale}x.pack.hd with RealESRGAN Anime 6B...")
    print(f"==========================================")

    blocks = {}
    total_blocks_added = 0

    # 1. Process all 61 Bitmaps (story cutscenes, menus, logos)
    bm_dir = os.path.join(FILES_ROOT, '2d', 'bitmap')
    bm_upscaled_dir = os.path.join(ROOT, 'extracted', 'images', 'anime_esrgan_bitmaps')
    bm_files = []
    for dp, _, fs in os.walk(bm_dir):
        for f in fs:
            full = os.path.join(dp, f)
            d = open(full, 'rb').read()
            if d[:4] == b' PMB':
                bm_files.append(full)

    print(f"Processing {len(bm_files)} full-screen bitmaps...")
    for idx, bm_path in enumerate(bm_files):
        d = open(bm_path, 'rb').read()
        try:
            idx_bytes, end = lz10(d, 8)
            pl = struct.unpack('<I', d[end:end+4])[0]
            pp = d[end+4:end+4+pl].decode('latin1')
            p = open(os.path.join(FILES_ROOT, pp), 'rb').read()
        except Exception as e:
            continue

        nc = struct.unpack('<I', p[4:8])[0] // 2
        lo_u32 = np.zeros(256 * 192, dtype=np.uint32)
        lo_bgra = np.zeros((192, 256, 4), dtype=np.uint8)

        for k in range(256 * 192):
            v = idx_bytes[k] if k < len(idx_bytes) else 0
            if v and v < nc:
                c16 = struct.unpack('<H', p[8 + v*2:10 + v*2])[0]
                val = rgb555(c16)
                lo_u32[k] = val
                lo_bgra[k // 256, k % 256] = [val & 0xff, (val >> 8) & 0xff, (val >> 16) & 0xff, (val >> 24) & 0xff]

        # Check if pre-upscaled file exists
        rel_png = os.path.relpath(bm_path, bm_dir).replace(os.sep, '__') + '.png'
        pre_path = os.path.join(bm_upscaled_dir, rel_png)
        if os.path.exists(pre_path):
            data = np.fromfile(pre_path, dtype=np.uint8)
            im4x = cv2.imdecode(data, cv2.IMREAD_UNCHANGED)
            if len(im4x.shape) == 2:
                im4x = cv2.cvtColor(im4x, cv2.COLOR_GRAY2BGRA)
            elif im4x.shape[2] == 3:
                im4x = cv2.cvtColor(im4x, cv2.COLOR_BGR2BGRA)
        else:
            im4x = upscale_image(lo_bgra)

        # Scale to target: (256 * scale, 192 * scale)
        target_w = 256 * scale
        target_h = 192 * scale
        if im4x.shape[1] != target_w or im4x.shape[0] != target_h:
            im_scaled = cv2.resize(im4x, (target_w, target_h), interpolation=cv2.INTER_LANCZOS4)
        else:
            im_scaled = im4x

        # Extract blocks: 16x12 blocks
        for by in range(12):
            for bx in range(16):
                x0 = bx * BLK
                y0 = by * BLK
                patch = []
                empty = True
                for y in range(PATCH):
                    sy = min(max(y0 + y - MARGIN, 0), 191)
                    for x in range(PATCH):
                        sx = min(max(x0 + x - MARGIN, 0), 255)
                        c = int(lo_u32[sy * 256 + sx])
                        patch.append(c)
                        if c != 0:
                            empty = False
                if not empty:
                    key = hash_patch(patch, scale)
                    y_start = by * BLK * scale
                    y_end = (by + 1) * BLK * scale
                    x_start = bx * BLK * scale
                    x_end = (bx + 1) * BLK * scale
                    block = im_scaled[y_start:y_end, x_start:x_end]
                    blocks[key] = block.tobytes()
                    total_blocks_added += 1

        if (idx + 1) % 20 == 0 or (idx + 1) == len(bm_files):
            print(f"  Processed {idx + 1}/{len(bm_files)} bitmaps (cached blocks: {len(blocks)})...")

    # 2. Process all Playfields (26 graphical VNFP playfields)
    pf_dir = os.path.join(FILES_ROOT, '2d', 'playfield')
    apls = [os.path.join(dp, f) for dp, dn, fn in os.walk(pf_dir) for f in fn if f.endswith('.apl')]
    valid_apls = []
    for path in apls:
        d = open(path, 'rb').read()
        if d[:4] != b'VNFP': continue
        kl = struct.unpack('<I', d[8:12])[0]
        kp = d[12:12+kl].decode('latin1')
        kit_path = os.path.join(FILES_ROOT, kp)
        if not os.path.exists(kit_path): continue
        k = open(kit_path, 'rb').read()
        if k[:4] != b'VNKT': continue
        ntiles = k[6] | (k[7] << 8)
        if ntiles > 0 and ntiles <= 1024:
            valid_apls.append(path)

    print(f"\nProcessing {len(valid_apls)} graphical playfields...")
    for idx, path in enumerate(valid_apls):
        d = open(path, 'rb').read()
        kl = struct.unpack('<I', d[8:12])[0]
        kp = d[12:12+kl].decode('latin1')
        k = open(os.path.join(FILES_ROOT, kp), 'rb').read()
        ntiles = k[6] | (k[7] << 8)
        pl = struct.unpack('<I', k[13:17])[0]
        pp = k[17:17+pl].decode('latin1')
        p = open(os.path.join(FILES_ROOT, pp), 'rb').read()
        tiles, _ = lz10(k, 17 + pl + 4)
        nc = struct.unpack('<I', p[4:8])[0] // 2

        for i in range(12 + kl, len(d) - 8):
            if d[i:i+4] == b'\x10\x00\x08\x00':
                try: m, _ = lz10(d, i)
                except: continue
                map_u16 = struct.unpack('<1024H', m[:2048])
                if not any(e & 0x3ff for e in map_u16): continue

                big_u32 = np.zeros(LW * LW, dtype=np.uint32)
                big_bgra = np.zeros((LW, LW, 4), dtype=np.uint8)

                for y in range(-MG, 256 + MG):
                    for x in range(-MG, 256 + MG):
                        px = x & 255; py = y & 255
                        ent = map_u16[(py >> 3) * 32 + (px >> 3)]
                        tx = px & 7; ty = py & 7
                        if ent & 0x400: tx = 7 - tx
                        if ent & 0x800: ty = 7 - ty
                        slot = ent & 0x3ff
                        t = slot - 512 if 512 <= slot < 960 else slot + 447 if 1 <= slot < 512 else -1
                        c = 0
                        if 0 <= t < ntiles:
                            idx_tile = tiles[t * 64 + ty * 8 + tx]
                            if idx_tile and idx_tile < nc:
                                c = rgb555(struct.unpack('<H', p[8 + idx_tile*2:10 + idx_tile*2])[0])
                        idx_lin = (y + MG) * LW + x + MG
                        big_u32[idx_lin] = c
                        if c:
                            big_bgra[y + MG, x + MG] = [c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff, (c >> 24) & 0xff]

                # Run RealESRGAN Anime on big_bgra (296x296)
                im4x = upscale_image(big_bgra) # 1184x1184
                target_sz = LW * scale
                if im4x.shape[1] != target_sz or im4x.shape[0] != target_sz:
                    im_scaled = cv2.resize(im4x, (target_sz, target_sz), interpolation=cv2.INTER_LANCZOS4)
                else:
                    im_scaled = im4x

                # Slicing 16x16 blocks
                for by in range(16):
                    for bx in range(16):
                        x0 = bx * BLK
                        y0 = by * BLK
                        patch = []
                        empty = True
                        for y in range(PATCH):
                            sy = y0 + y - MARGIN + MG
                            for x in range(PATCH):
                                sx = x0 + x - MARGIN + MG
                                c = int(big_u32[sy * LW + sx])
                                patch.append(c)
                                if c != 0:
                                    empty = False
                        if not empty:
                            key = hash_patch(patch, scale)
                            y_start = (y0 + MG) * scale
                            y_end = (y0 + MG + BLK) * scale
                            x_start = (x0 + MG) * scale
                            x_end = (x0 + MG + BLK) * scale
                            block = im_scaled[y_start:y_end, x_start:x_end]
                            blocks[key] = block.tobytes()

        print(f"  Processed {idx + 1}/{len(valid_apls)} playfields (cached blocks: {len(blocks)})...")

    # 3. Output container without contaminated legacy dynamic text blocks
    out_file = os.path.join(OUT_HD2D, f"blocks_{scale}x.pack.hd")
    print(f"\nTotal clean entries to write into blocks_{scale}x.pack.hd: {len(blocks)}")

    # 4. Save to container
    temp_out = out_file + ".tmp"
    with open(temp_out, 'wb') as f_out:
        hdr = struct.pack('<IIII', CACHE_MAGIC, CACHE_VER, scale, len(blocks))
        f_out.write(hdr)
        for k, px in blocks.items():
            f_out.write(struct.pack('<Q', k))
            f_out.write(px)

    os.replace(temp_out, out_file)
    file_size_mb = os.path.getsize(out_file) / 1024 / 1024
    print(f"SUCCESS! Wrote {out_file} ({file_size_mb:.2f} MB)")

if __name__ == "__main__":
    import sys
    scale = int(sys.argv[1]) if len(sys.argv) > 1 else 2
    bake_blocks(scale=scale)

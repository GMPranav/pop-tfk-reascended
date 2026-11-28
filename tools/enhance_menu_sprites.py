import os
import cv2
import numpy as np
import torch
from bake_hd2d_anime_esrgan import model, device, upscale_image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DUMP_DIR = os.path.join(ROOT, "game", "data", "textures_hd", "sprites_dump")
OUT_DIR = os.path.join(ROOT, "game", "data", "textures_hd", "sprites")
os.makedirs(OUT_DIR, exist_ok=True)

def upscale_word_sdf(im, scale=4):
    h, w = im.shape[:2]
    alpha = im[:, :, 3]
    mask_all = (alpha > 0).astype(np.uint8)
    if mask_all.sum() == 0:
        return np.zeros((h * scale, w * scale, 4), dtype=np.uint8)

    colors = np.unique(im[mask_all > 0][:, :3], axis=0)
    if len(colors) == 1:
        c = colors[0]
        pad = 2
        p_mask = np.pad(mask_all, pad, mode='constant')
        d_in = cv2.distanceTransform(p_mask, cv2.DIST_L2, 5)
        d_out = cv2.distanceTransform(1 - p_mask, cv2.DIST_L2, 5)
        sdf = d_in - d_out
        H, W = (h + 2 * pad) * scale, (w + 2 * pad) * scale
        sdf_hi = cv2.resize(sdf, (W, H), interpolation=cv2.INTER_CUBIC) * scale
        y0, y1 = pad * scale, (pad + h) * scale
        x0, x1 = pad * scale, (pad + w) * scale
        s = sdf_hi[y0:y1, x0:x1]
        a = np.clip((s + 0.3 * scale) / (1.0 * scale), 0.0, 1.0)
        a = a * a * (3.0 - 2.0 * a)
        out = np.zeros((h * scale, w * scale, 4), dtype=np.uint8)
        out[:, :, :3] = c
        out[:, :, 3] = np.clip(a * 255.0 + 0.5, 0, 255).astype(np.uint8)
        return out

    # 2 or more colors: separate foreground text fill from darker outline
    c0, c1 = colors[0].astype(np.float32), colors[1].astype(np.float32)
    fg_col = c1 if c1.mean() > c0.mean() else c0
    bg_col = c0 if c1.mean() > c0.mean() else c1

    d0 = np.linalg.norm(im[:, :, :3] - fg_col, axis=2)
    d1 = np.linalg.norm(im[:, :, :3] - bg_col, axis=2)
    mask_fg = (mask_all & (d0 < d1)).astype(np.uint8)

    pad = 3
    p_all = np.pad(mask_all, pad, mode='constant')
    p_fg = np.pad(mask_fg, pad, mode='constant')

    sdf_all = cv2.distanceTransform(p_all, cv2.DIST_L2, 5) - cv2.distanceTransform(1 - p_all, cv2.DIST_L2, 5)
    sdf_fg = cv2.distanceTransform(p_fg, cv2.DIST_L2, 5) - cv2.distanceTransform(1 - p_fg, cv2.DIST_L2, 5)

    H, W = (h + 2 * pad) * scale, (w + 2 * pad) * scale
    sdf_all_hi = cv2.resize(sdf_all, (W, H), interpolation=cv2.INTER_CUBIC) * scale
    sdf_fg_hi = cv2.resize(sdf_fg, (W, H), interpolation=cv2.INTER_CUBIC) * scale

    y0, y1 = pad * scale, (pad + h) * scale
    x0, x1 = pad * scale, (pad + w) * scale
    s_all = sdf_all_hi[y0:y1, x0:x1]
    s_fg = sdf_fg_hi[y0:y1, x0:x1]

    # anti-aliased alpha:
    a_all = np.clip((s_all + 0.3 * scale) / (1.0 * scale), 0.0, 1.0)
    a_all = a_all * a_all * (3.0 - 2.0 * a_all)

    # fg blend factor:
    a_fg = np.clip((s_fg + 0.2 * scale) / (1.0 * scale), 0.0, 1.0)
    a_fg = a_fg * a_fg * (3.0 - 2.0 * a_fg)

    out = np.zeros((h * scale, w * scale, 4), dtype=np.uint8)
    for c in range(3):
        col_c = bg_col[c] * (1.0 - a_fg) + fg_col[c] * a_fg
        out[:, :, c] = np.clip(col_c + 0.5, 0, 255).astype(np.uint8)
    out[:, :, 3] = np.clip(a_all * 255.0 + 0.5, 0, 255).astype(np.uint8)
    return out

# Multi-slice words to stitch horizontally before SDF vectorization
WORDS = [
    # ENGLISH (Language screen)
    ["e311e67c13895538.png", "b91d3b89ced88808.png", "8b0c1b576a42642f.png"],
    # FRANCAIS (Language screen)
    ["b830ecc60333d175.png", "f42402c7d4e1795f.png", "d520d5aa32815566.png"],
    # DEUTSCH (Language screen)
    ["7f688f6b9a1bcc78.png", "6099fe1f4e648fd0.png"],
    # ITALIANO (Language screen)
    ["d3fb26a5556ed9fb.png", "26bdadc0310d90b5.png", "9d759d150628a77b.png"],
    # ESPANOL (Language screen)
    ["f361669f2c6d04d8.png", "2aa00532629c91bc.png"],

    # LOAD GAME (Main Menu Upper Screen)
    ["06cbec65071a2c67.png", "df0374cf46509832.png", "002e95f1d05bcb99.png", "b80ff50601521e19.png"],

    # CONTINUE (Main Menu Lower Screen)
    ["6de6f95eaa055172.png", "1484050d2073c1a4.png", "70aafcc4671d9eb3.png"],

    # OPTIONS (Main Menu Lower Screen)
    ["89f4cddef1bc46eb.png", "669c1529614a8bb4.png"],

    # ERASE (Main Menu Lower Screen)
    ["b336a4bd16953cf6.png", "a9eb22071ef9f956.png"],

    # A Button Prompt
    ["a705ce35b2f74c22.png"],
]

# Save slot buttons and empty slots
SLOT_SPRITES = [
    "15750d83a6bf810f.png",
    "2032a008b62c4ef5.png",
    "71b152ce4d9225cc.png",
    "8803151e0cb6b158.png",
    "204c631aca372e51.png"
]

processed = set()

print(f"Processing {len(WORDS)} multi-slice text words with seamless subpixel vector SDF...")
for word_files in WORDS:
    slices = []
    widths = []
    height = 0
    valid = True
    for fn in word_files:
        p = os.path.join(DUMP_DIR, fn)
        if not os.path.exists(p):
            print(f"Warning: missing {fn}")
            valid = False
            break
        im = cv2.imread(p, cv2.IMREAD_UNCHANGED)
        slices.append(im)
        widths.append(im.shape[1])
        height = im.shape[0]

    if not valid: continue

    stitched = np.hstack(slices) if len(slices) > 1 else slices[0]
    hd_stitched = upscale_word_sdf(stitched, scale=4)

    # Slice back into 4x parts
    x_curr = 0
    for idx, fn in enumerate(word_files):
        w_orig = widths[idx]
        w_hd = w_orig * 4
        h_hd = height * 4
        slice_hd = hd_stitched[:, x_curr:x_curr + w_hd]
        x_curr += w_hd
        out_path = os.path.join(OUT_DIR, fn)
        cv2.imwrite(out_path, slice_hd)
        processed.add(fn)
        print(f"  Wrote HD vector text: {fn} ({slice_hd.shape[1]}x{slice_hd.shape[0]})")

print(f"\nProcessing {len(SLOT_SPRITES)} save slot buttons with vector SDF...")
for fn in SLOT_SPRITES:
    p = os.path.join(DUMP_DIR, fn)
    if not os.path.exists(p): continue
    im = cv2.imread(p, cv2.IMREAD_UNCHANGED)
    hd = upscale_word_sdf(im, scale=4)
    out_path = os.path.join(OUT_DIR, fn)
    cv2.imwrite(out_path, hd)
    processed.add(fn)
    print(f"  Wrote HD slot button: {fn} ({hd.shape[1]}x{hd.shape[0]})")

# RealESRGAN Anime 6B for all remaining UI elements (scroll borders, ornate parchment frames)
all_dumped = [f for f in os.listdir(DUMP_DIR) if f.endswith('.png')]
remaining = [f for f in all_dumped if f not in processed]

print(f"\nProcessing {len(remaining)} remaining UI elements with RealESRGAN Anime 6B on {device}...")
for fn in remaining:
    p = os.path.join(DUMP_DIR, fn)
    im = cv2.imread(p, cv2.IMREAD_UNCHANGED)
    if im is None: continue
    hd = upscale_image(im)
    out_path = os.path.join(OUT_DIR, fn)
    cv2.imwrite(out_path, hd)
    print(f"  Wrote RealESRGAN UI element: {fn} ({hd.shape[1]}x{hd.shape[0]})")

print("\nSUCCESS! All menu and UI sprites generated in game/data/textures_hd/sprites/!")

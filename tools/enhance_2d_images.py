"""Enhances the exported 2D pictures (extracted/images/bitmaps, backgrounds) beyond what the in-game 2D upscaler does:
  1. colour bleeding under transparent pixels,
  2. bilateral denoise of the palette dithering,
  3. Lanczos upsampling,
  4. iterative back-projection (6 rounds),
  5. edge-directed smoothing along the edges (removes the staircase of the 1-pixel art),
  6. a clamped unsharp mask (no ringing),
  7. smooth anti-aliased transparency masks.
Needs numpy + opencv-python. usage: python tools/enhance_2d_images.py [images_dir] [scale]
Output: <images_dir>/enhanced_<scale>x/{bitmaps,backgrounds}/ and <images_dir>/enhanced_compare/ (nearest | current in-game method | this)."""
import os, sys
import numpy as np
import cv2

IMG = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'extracted', 'images')
S = int(sys.argv[2]) if len(sys.argv) > 2 else 4


def bleed(rgb, mask):
    """fill the colour of transparent pixels from the opaque neighbours so edges do not pick up black"""
    out = rgb.copy(); known = (mask > 0.02).astype(np.uint8)
    k = np.ones((3, 3), np.uint8)
    for _ in range(12):
        if known.all(): break
        num = cv2.filter2D(out * known[..., None], -1, k.astype(np.float32), borderType=cv2.BORDER_REPLICATE)
        den = cv2.filter2D(known.astype(np.float32), -1, k.astype(np.float32), borderType=cv2.BORDER_REPLICATE)
        fill = (known == 0) & (den > 0)
        out[fill] = num[fill] / den[fill][:, None]
        known = np.maximum(known, fill.astype(np.uint8))
    return out


def directional_smooth(img, strength=1.0, half=None):
    """smooths along the local edge direction (structure tensor), leaving the across-edge profile alone"""
    if half is None: half = S + 1
    chans = img.shape[2] if img.ndim == 3 else 1
    g = img.mean(axis=2) if img.ndim == 3 else img
    g = cv2.GaussianBlur(g, (0, 0), S * 0.5)
    gx = cv2.Sobel(g, cv2.CV_32F, 1, 0, ksize=3); gy = cv2.Sobel(g, cv2.CV_32F, 0, 1, ksize=3)
    jxx = cv2.GaussianBlur(gx * gx, (0, 0), S * 0.7); jxy = cv2.GaussianBlur(gx * gy, (0, 0), S * 0.7); jyy = cv2.GaussianBlur(gy * gy, (0, 0), S * 0.7)
    theta = 0.5 * np.arctan2(2 * jxy, jxx - jyy)                       # gradient direction
    tx, ty = -np.sin(theta), np.cos(theta)                             # tangent (along the edge)
    tr = jxx + jyy; coh = np.sqrt((jxx - jyy) ** 2 + 4 * jxy ** 2) / (tr + 1e-3)
    energy = np.clip(np.sqrt(tr) / 40.0, 0, 1)
    w_edge = (coh * energy * strength).astype(np.float32)               # only real, straight edges are smoothed
    h, w = g.shape; xs, ys = np.meshgrid(np.arange(w, dtype=np.float32), np.arange(h, dtype=np.float32))
    acc = np.zeros_like(img, dtype=np.float32); wsum = 0.0
    for k in range(-half, half + 1):
        wk = np.exp(-(k * k) / (2 * (half * 0.55) ** 2))
        s = cv2.remap(img, xs + tx * k, ys + ty * k, cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)
        acc += wk * s; wsum += wk
    sm = acc / wsum
    a = w_edge[..., None] if img.ndim == 3 else w_edge
    return img * (1 - a) + sm * a


def clamped_unsharp(img, amount=0.7, sigma=None):
    sigma = sigma or S * 0.55
    blur = cv2.GaussianBlur(img, (0, 0), sigma)
    k = np.ones((S + 1, S + 1), np.uint8)
    lo, hi = cv2.erode(img, k), cv2.dilate(img, k)
    return np.clip(img + amount * (img - blur), lo, hi)


def enhance(rgba):
    """rgba: float32 HxWx4 (0..255, straight alpha) -> float32 (H*S)x(W*S)x4"""
    h, w = rgba.shape[:2]
    rgb, a = rgba[..., :3].copy(), rgba[..., 3] / 255.0
    has_alpha = a.min() < 0.999
    if has_alpha: rgb = bleed(rgb, a)
    den = cv2.bilateralFilter(rgb, 5, 20, 1.6)
    den = cv2.bilateralFilter(den, 5, 14, 1.2)
    big = (h * S, w * S)
    hr = cv2.resize(den, big[::-1], interpolation=cv2.INTER_LANCZOS4)
    for _ in range(6):                                                  # back-projection
        down = cv2.resize(hr, (w, h), interpolation=cv2.INTER_AREA)
        hr += cv2.resize(den - down, big[::-1], interpolation=cv2.INTER_CUBIC)
    hr = directional_smooth(np.clip(hr, 0, 255), 1.0)
    hr = clamped_unsharp(hr, 0.7)
    out = np.zeros((*big, 4), np.float32); out[..., :3] = np.clip(hr, 0, 255)
    if has_alpha:
        ah = cv2.resize(a.astype(np.float32), big[::-1], interpolation=cv2.INTER_LANCZOS4)
        ah = directional_smooth(np.clip(ah, 0, 1), 1.0)
        t = np.clip((ah - 0.3) / 0.4, 0, 1); out[..., 3] = (t * t * (3 - 2 * t)) * 255
    else:
        out[..., 3] = 255
    return out


def current_ingame(rgba):
    """what the in-game upscaler does (Lanczos + 2 back-projection rounds + local clamp), for the comparison pictures"""
    h, w = rgba.shape[:2]; rgb = rgba[..., :3].copy(); big = (h * S, w * S)
    hr = cv2.resize(rgb, big[::-1], interpolation=cv2.INTER_LANCZOS4)
    for _ in range(2):
        hr += cv2.resize(rgb - cv2.resize(hr, (w, h), interpolation=cv2.INTER_AREA), big[::-1], interpolation=cv2.INTER_CUBIC)
    lo = cv2.resize(cv2.erode(rgb, np.ones((3, 3), np.uint8)), big[::-1], interpolation=cv2.INTER_NEAREST)
    hi = cv2.resize(cv2.dilate(rgb, np.ones((3, 3), np.uint8)), big[::-1], interpolation=cv2.INTER_NEAREST)
    out = np.zeros((*big, 4), np.float32); out[..., :3] = np.clip(hr, lo, hi); out[..., 3] = 255
    return out


def load(path):
    im = cv2.imread(path, cv2.IMREAD_UNCHANGED)
    if im.ndim == 2: im = cv2.cvtColor(im, cv2.COLOR_GRAY2BGRA)
    elif im.shape[2] == 3: im = cv2.cvtColor(im, cv2.COLOR_BGR2BGRA)
    return cv2.cvtColor(im, cv2.COLOR_BGRA2RGBA).astype(np.float32)


def save(path, rgba):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    cv2.imwrite(path, cv2.cvtColor(np.clip(rgba + 0.5, 0, 255).astype(np.uint8), cv2.COLOR_RGBA2BGRA))


if __name__ == '__main__':
    out_root = os.path.join(IMG, 'enhanced_%dx' % S); n = 0
    sample = {'bitmaps': ['vgn_000', 'ubi_logo', 'legal'], 'backgrounds': ['menu_mainmenuup_layer1', 'menu_mainmenu_layer1', 'menupause_parchemin_layer1']}
    for folder in ('bitmaps', 'backgrounds'):
        d = os.path.join(IMG, folder)
        if not os.path.isdir(d): continue
        for name in sorted(os.listdir(d)):
            src = load(os.path.join(d, name)); res = enhance(src)
            save(os.path.join(out_root, folder, name), res); n += 1
            if os.path.splitext(name)[0] in sample[folder]:
                near = cv2.resize(src, (src.shape[1] * S, src.shape[0] * S), interpolation=cv2.INTER_NEAREST)
                cmp_img = np.concatenate([near, current_ingame(src), res], axis=1)
                save(os.path.join(IMG, 'enhanced_compare', os.path.splitext(name)[0] + '_nearest_ingame_new.png'), cmp_img)
            print(folder, name, flush=True)
    print('done:', n, 'pictures ->', os.path.abspath(out_root))

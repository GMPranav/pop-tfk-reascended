"""Before/after sheets for the 3D textures: nearest | current texture remaster | improved pipeline (tools/enhance_2d_images.py).
usage: python -I tools/preview_3d_textures.py   (reads extracted/images/textures_3d and textures_3d_hd)"""
import os, sys
import numpy as np, cv2, importlib.util
spec = importlib.util.spec_from_file_location('enhance_2d_images', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'enhance_2d_images.py'))
E = importlib.util.module_from_spec(spec); sys.argv = sys.argv[:1]; spec.loader.exec_module(E)      # (loaded by path, so that tools/ is not added to sys.path)

IMG = os.path.join(os.path.dirname(__file__), '..', 'extracted', 'images')
SRC = os.path.join(IMG, 'textures_3d'); HD = os.path.join(IMG, 'textures_3d_hd')


def periodic(rgba):
    a = rgba[..., :3]; edge = np.abs(a[:, 0] - a[:, -1]).mean() + np.abs(a[0] - a[-1]).mean()
    inner = np.abs(a[:, a.shape[1] // 2] - a[:, a.shape[1] // 2 - 1]).mean() + np.abs(a[a.shape[0] // 2] - a[a.shape[0] // 2 - 1]).mean()
    return edge < inner * 1.5 + 4


def enhance_tex(rgba):
    h, w = rgba.shape[:2]; E.S = 4 if max(h, w) <= 64 else 2
    if periodic(rgba):                                              # tiling texture: filter across the seams, keep the middle copy
        big = np.tile(rgba, (3, 3, 1)); r = E.enhance(big); s = E.S
        return r[h * s:2 * h * s, w * s:2 * w * s]
    return E.enhance(rgba)


def cell(img, size=256):
    im = cv2.resize(img, (size, size), interpolation=cv2.INTER_AREA if img.shape[0] > size else cv2.INTER_NEAREST)
    bg = np.full((size, size, 3), 70, np.float32); a = im[..., 3:4] / 255.0
    return np.concatenate([im[..., :3] * a + bg * (1 - a), np.full((size, size, 1), 255, np.float32)], axis=2)


if __name__ == '__main__':
    names = sorted(os.listdir(SRC))
    pick = names[::max(1, len(names) // 24)][:24]
    rows = []
    for n in pick:
        src = E.load(os.path.join(SRC, n)); new = enhance_tex(src)
        hdp = os.path.join(HD, n); cur = E.load(hdp) if os.path.exists(hdp) else None
        near = cv2.resize(src, (256, 256), interpolation=cv2.INTER_NEAREST)
        cur = cur if cur is not None else near
        row = np.concatenate([cell(near), cell(cur), cell(new)], axis=1)
        row = np.ascontiguousarray(np.clip(row, 0, 255).astype(np.uint8))
        cv2.putText(row, n[-44:], (4, 12), cv2.FONT_HERSHEY_SIMPLEX, 0.38, (255, 255, 255, 255), 1, cv2.LINE_AA)
        row = row.astype(np.float32)
        rows.append(row); print(n, flush=True)
    for i in range(0, len(rows), 8):
        E.save(os.path.join(IMG, 'enhanced_compare_3d', 'textures_%d.png' % (i // 8 + 1)), np.concatenate(rows[i:i + 8], axis=0))
    print('sheets in', os.path.abspath(os.path.join(IMG, 'enhanced_compare_3d')))

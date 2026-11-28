import os
import sys
import glob
import time
import cv2
import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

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

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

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

device = torch.device('cuda' if torch.cuda.is_available() else 'cpu')
print(f"Loading RealESRGAN_x4plus_anime_6B on {device}...")
model = RRDBNet(num_in_ch=3, num_out_ch=3, scale=4, num_feat=64, num_block=6, num_grow_ch=32).to(device)
ckpt = torch.load(MODEL_PATH, map_location=device)
model.load_state_dict(ckpt['params_ema'] if 'params_ema' in ckpt else ckpt)
model.eval()

@torch.no_grad()
def upscale_tensor(t):
    # t is (1, 3, H, W) float32 in [0, 1] on device
    out = model(t)
    return out

def upscale_image(im):
    h, w = im.shape[:2]
    has_alpha = (len(im.shape) > 2 and im.shape[2] == 4)
    if has_alpha:
        bgr = im[:, :, :3]
        alpha = im[:, :, 3]
        mask_trans = (alpha == 0).astype(np.uint8)
        if np.any(mask_trans) and not np.all(mask_trans):
            bgr_clean = cv2.inpaint(bgr, mask_trans, 3, cv2.INPAINT_TELEA)
        else:
            bgr_clean = bgr

        # RGB
        t_rgb = torch.from_numpy(bgr_clean).permute(2, 0, 1).unsqueeze(0).float().to(device) / 255.0
        out_rgb = upscale_tensor(t_rgb).squeeze(0).permute(1, 2, 0).cpu().numpy()
        out_rgb = np.clip(out_rgb * 255.0, 0, 255).astype(np.uint8)

        # Alpha
        a3 = np.dstack([alpha, alpha, alpha])
        t_a = torch.from_numpy(a3).permute(2, 0, 1).unsqueeze(0).float().to(device) / 255.0
        out_a = upscale_tensor(t_a).squeeze(0).permute(1, 2, 0).cpu().numpy()[:, :, 0]
        out_a = np.clip(out_a * 255.0, 0, 255).astype(np.uint8)

        return np.dstack([out_rgb, out_a])
    else:
        if len(im.shape) == 2:
            im = cv2.cvtColor(im, cv2.COLOR_GRAY2BGR)
        t_rgb = torch.from_numpy(im).permute(2, 0, 1).unsqueeze(0).float().to(device) / 255.0
        out_rgb = upscale_tensor(t_rgb).squeeze(0).permute(1, 2, 0).cpu().numpy()
        return np.clip(out_rgb * 255.0, 0, 255).astype(np.uint8)

def process_directory(src_dir, dst_dir, label):
    os.makedirs(dst_dir, exist_ok=True)
    files = sorted(glob.glob(os.path.join(src_dir, "*.png")))
    print(f"\nProcessing {len(files)} {label} from {src_dir} -> {dst_dir}...")
    t0 = time.time()
    for idx, path in enumerate(files):
        im = cv2.imread(path, cv2.IMREAD_UNCHANGED)
        if im is None: continue
        res = upscale_image(im)
        out_path = os.path.join(dst_dir, os.path.basename(path))
        cv2.imwrite(out_path, res)
        if (idx + 1) % 50 == 0 or (idx + 1) == len(files):
            elapsed = time.time() - t0
            print(f"  [{label}] {idx + 1}/{len(files)} ({elapsed:.1f}s)")
    print(f"Finished {label} in {time.time() - t0:.1f}s.")

def main():
    # 1. 3D Textures (737 textures)
    src_3d = os.path.join(ROOT, "extracted", "images", "textures_3d")
    dst_3d = os.path.join(ROOT, "extracted", "images", "anime_esrgan_3d")
    process_directory(src_3d, dst_3d, "3D Textures")

    # 2. 2D Bitmaps (61 bitmaps)
    src_bm = os.path.join(ROOT, "extracted", "images", "bitmaps")
    dst_bm = os.path.join(ROOT, "extracted", "images", "anime_esrgan_bitmaps")
    process_directory(src_bm, dst_bm, "2D Bitmaps")

    # 3. 2D Backgrounds (6 backgrounds)
    src_bg = os.path.join(ROOT, "extracted", "images", "backgrounds")
    dst_bg = os.path.join(ROOT, "extracted", "images", "anime_esrgan_backgrounds")
    process_directory(src_bg, dst_bg, "2D Backgrounds")

    # 4. 2D Sprites
    src_sp = os.path.join(ROOT, "game", "data", "textures_hd", "sprites_dump")
    dst_sp = os.path.join(ROOT, "extracted", "images", "anime_esrgan_sprites")
    process_directory(src_sp, dst_sp, "2D In-Game Sprites")

    print("\nAll textures and sprites upscaled with RealESRGAN_x4plus_anime_6B and saved to extracted/images!")

if __name__ == "__main__":
    main()

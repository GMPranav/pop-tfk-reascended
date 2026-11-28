"""Prince of Persia: The Fallen King - Texture Remaster Neural Training Pipeline
Trains a compact, stylized super-resolution network using authentic Prince of Persia (2008)
high-resolution textures as ground truth, degraded through a realistic Nintendo DS pipeline.

Exports trained weights to a lightweight, flat binary format (tfk_tex_model.bin)
that runs natively in C++ inside pc/texremaster.c during asset extraction.
"""

import os
import glob
import math
import struct
import argparse
import numpy as np
import cv2

try:
    import torch
    import torch.nn as nn
    import torch.nn.functional as F
    from torch.utils.data import Dataset, DataLoader
    import torchvision.models as models
    HAS_TORCH = True
except ImportError:
    HAS_TORCH = False


# ==============================================================================
# 1. Nintendo DS Hardware Degradation Simulation
# ==============================================================================

def ds_degrade_np(hr_rgb, scale=4):
    """Degrades an HR patch (H, W, 3) in [0, 255] float32 to emulate Nintendo DS texture hardware:
       1. Area downsampling to DS resolution (e.g. 128x128 -> 32x32).
       2. 15-bit RGB555 quantisation (5 bits per channel, step = 255/31).
       3. Palettization / clustering (16 or 256 colors) with optional dithering.
    """
    h, w = hr_rgb.shape[:2]
    lw, lh = max(4, w // scale), max(4, h // scale)

    # 1. Downsample
    lr = cv2.resize(hr_rgb, (lw, lh), interpolation=cv2.INTER_AREA)

    # 2. DS 15-bit color (RGB555)
    lr_555 = np.floor(lr * (31.0 / 255.0) + 0.5) * (255.0 / 31.0)

    # 3. Palette quantisation simulation (emulates 4bpp / 8bpp VRAM textures)
    if np.random.rand() > 0.4:
        # Quantize to 16 or 64 palette entries via fast spatial clustering
        n_clusters = np.random.choice([16, 32, 64])
        pixels = lr_555.reshape(-1, 3).astype(np.float32)
        criteria = (cv2.TERM_CRITERIA_EPS + cv2.TERM_CRITERIA_MAX_ITER, 10, 1.0)
        flags = cv2.KMEANS_RANDOM_CENTERS
        compactness, labels, centers = cv2.kmeans(pixels, n_clusters, None, criteria, 3, flags)
        quantized = centers[labels.flatten()].reshape(lh, lw, 3)

        # 20% chance of dithering noise
        if np.random.rand() > 0.7:
            noise = np.random.uniform(-4.0, 4.0, size=quantized.shape)
            quantized = np.clip(quantized + noise, 0, 255)
            quantized = np.floor(quantized * (31.0 / 255.0) + 0.5) * (255.0 / 31.0)

        lr_out = quantized
    else:
        lr_out = lr_555

    return np.clip(lr_out, 0, 255).astype(np.float32)


# ==============================================================================
# 2. Dataset: Samples HR patches from Prince of Persia 2008 Textures
# ==============================================================================

if HAS_TORCH:
    class PoP2008Dataset(Dataset):
        def __init__(self, root_dir, hr_patch_size=128, scale=4, max_samples=4000):
            self.hr_patch_size = hr_patch_size
            self.scale = scale
            self.lr_patch_size = hr_patch_size // scale
            
            # Find all diffuse textures
            patterns = [
                os.path.join(root_dir, "**", "*diffuse*.png"),
                os.path.join(root_dir, "**", "*diffuse*.tga"),
                os.path.join(root_dir, "**", "*map*.png")
            ]
            self.files = []
            for p in patterns:
                self.files.extend(glob.glob(p, recursive=True))
            
            # Filter out tiny icon maps, stamina widgets, etc.
            valid_files = []
            for f in self.files:
                fn = os.path.basename(f).lower()
                if "stamina" in f.lower() or "dot" in f.lower() or "button" in f.lower():
                    continue
                valid_files.append(f)
            self.files = sorted(list(set(valid_files)))
            print(f"[Dataset] Found {len(self.files)} high-resolution reference textures in {root_dir}")
            
            self.max_samples = max_samples

        def __len__(self):
            return self.max_samples

        def __getitem__(self, idx):
            # Select random texture
            img_path = self.files[idx % len(self.files)]
            try:
                # Read with numpy to avoid Windows unicode path issues
                data = np.fromfile(img_path, dtype=np.uint8)
                img = cv2.imdecode(data, cv2.IMREAD_COLOR) # BGR
            except Exception:
                img = None

            if img is None or img.shape[0] < self.hr_patch_size or img.shape[1] < self.hr_patch_size:
                # Fallback to dummy patch if read fails
                img = np.full((self.hr_patch_size, self.hr_patch_size, 3), 128, dtype=np.uint8)

            img = cv2.cvtColor(img, cv2.COLOR_BGR2RGB)
            h, w = img.shape[:2]

            # Random crop
            y = np.random.randint(0, h - self.hr_patch_size + 1)
            x = np.random.randint(0, w - self.hr_patch_size + 1)
            hr_patch = img[y:y + self.hr_patch_size, x:x + self.hr_patch_size].astype(np.float32)

            # Random horizontal / vertical flip
            if np.random.rand() > 0.5:
                hr_patch = np.fliplr(hr_patch)
            if np.random.rand() > 0.5:
                hr_patch = np.flipud(hr_patch)

            # Generate degraded DS low-res input
            lr_patch = ds_degrade_np(hr_patch, scale=self.scale)

            # Compute Lanczos upscaled base for additive residual formulation
            base_patch = cv2.resize(lr_patch, (self.hr_patch_size, self.hr_patch_size),
                                    interpolation=cv2.INTER_LANCZOS4)

            # Convert to PyTorch Tensors [C, H, W] in range [0, 1]
            t_hr = torch.from_numpy(hr_patch.transpose(2, 0, 1) / 255.0).float()
            t_lr = torch.from_numpy(lr_patch.transpose(2, 0, 1) / 255.0).float()
            t_base = torch.from_numpy(base_patch.transpose(2, 0, 1) / 255.0).float()

            return t_lr, t_base, t_hr


# ==============================================================================
# 3. Compact Neural Super-Resolution Architecture
# ==============================================================================

if HAS_TORCH:
    class ResBlock(nn.Module):
        def __init__(self, channels=48):
            super().__init__()
            self.c1 = nn.Conv2d(channels, channels, kernel_size=3, padding=1)
            self.act = nn.LeakyReLU(0.2, inplace=True)
            self.c2 = nn.Conv2d(channels, channels, kernel_size=3, padding=1)

        def forward(self, x):
            return x + self.c2(self.act(self.c1(x)))

    class TFKDetailNet(nn.Module):
        """Compact Residual Network designed for microsecond C++ CPU inference:
           - Total parameters: ~245,000 (~980 KB float32 weights)
           - Primitive operations only: Conv3x3, LeakyReLU, Add, PixelShuffle
           - Learns high-frequency detail residuals on top of Lanczos base
        """
        def __init__(self, in_c=3, out_c=3, num_feats=48, num_blocks=6, scale=4):
            super().__init__()
            self.scale = scale
            self.head = nn.Conv2d(in_c, num_feats, kernel_size=3, padding=1)
            self.act = nn.LeakyReLU(0.2, inplace=True)

            self.body = nn.Sequential(*[ResBlock(num_feats) for _ in range(num_blocks)])
            self.body_conv = nn.Conv2d(num_feats, num_feats, kernel_size=3, padding=1)

            if scale == 4:
                # 2 stages of 2x PixelShuffle
                self.up1 = nn.Conv2d(num_feats, num_feats * 4, kernel_size=3, padding=1)
                self.ps1 = nn.PixelShuffle(2)
                self.up2 = nn.Conv2d(num_feats, num_feats * 4, kernel_size=3, padding=1)
                self.ps2 = nn.PixelShuffle(2)
            elif scale == 2:
                self.up1 = nn.Conv2d(num_feats, num_feats * 4, kernel_size=3, padding=1)
                self.ps1 = nn.PixelShuffle(2)
            else:
                raise ValueError(f"Unsupported scale {scale}")

            self.tail = nn.Conv2d(num_feats, out_c, kernel_size=3, padding=1)

        def forward(self, lr, base=None):
            h = self.act(self.head(lr))
            res = self.body_conv(self.body(h))
            h = h + res

            if self.scale == 4:
                h = self.act(self.ps1(self.up1(h)))
                h = self.act(self.ps2(self.up2(h)))
            elif self.scale == 2:
                h = self.act(self.ps1(self.up1(h)))

            detail = self.tail(h)

            if base is not None:
                out = torch.clamp(base + detail, 0.0, 1.0)
            else:
                out = torch.clamp(detail, 0.0, 1.0)
            return out


# ==============================================================================
# 4. PatchGAN Discriminator & Perceptual VGG Loss
# ==============================================================================

if HAS_TORCH:
    class PatchDiscriminator(nn.Module):
        """Classifies local 70x70 patches as real PoP 2008 art or synthetic blur."""
        def __init__(self, in_c=3, ndf=32):
            super().__init__()
            self.net = nn.Sequential(
                nn.Conv2d(in_c, ndf, 4, stride=2, padding=1),
                nn.LeakyReLU(0.2, True),
                nn.Conv2d(ndf, ndf * 2, 4, stride=2, padding=1),
                nn.BatchNorm2d(ndf * 2),
                nn.LeakyReLU(0.2, True),
                nn.Conv2d(ndf * 2, ndf * 4, 4, stride=2, padding=1),
                nn.BatchNorm2d(ndf * 4),
                nn.LeakyReLU(0.2, True),
                nn.Conv2d(ndf * 4, 1, 4, stride=1, padding=1)
            )

        def forward(self, x):
            return self.net(x)

    class VGGFeatureLoss(nn.Module):
        def __init__(self, device):
            super().__init__()
            try:
                vgg = models.vgg19(weights=models.VGG19_Weights.DEFAULT).features[:16].to(device).eval()
                for p in vgg.parameters():
                    p.requires_grad = False
                self.vgg = vgg
                self.has_vgg = True
            except Exception as e:
                print(f"[Warning] Could not load online VGG19 ({e}), using Laplacian edge loss fallback.")
                self.has_vgg = False

        def forward(self, sr, hr):
            if self.has_vgg:
                mean = torch.tensor([0.485, 0.456, 0.406], device=sr.device).view(1, 3, 1, 1)
                std = torch.tensor([0.229, 0.224, 0.225], device=sr.device).view(1, 3, 1, 1)
                sr_norm = (sr - mean) / std
                hr_norm = (hr - mean) / std
                return F.l1_loss(self.vgg(sr_norm), self.vgg(hr_norm))
            else:
                # High-frequency edge difference
                lap_k = torch.tensor([[0, 1, 0], [1, -4, 1], [0, 1, 0]], dtype=torch.float32, device=sr.device).view(1, 1, 3, 3).repeat(3, 1, 1, 1)
                sr_lap = F.conv2d(sr, lap_k, padding=1, groups=3)
                hr_lap = F.conv2d(hr, lap_k, padding=1, groups=3)
                return F.l1_loss(sr_lap, hr_lap)


# ==============================================================================
# 5. Native C++ Weight Export
# ==============================================================================

def export_weights_binary(model, out_path, scale=4, num_feats=48, num_blocks=6):
    """Exports model weights into a clean, flat binary layout for native C++ loading:
       Header (32 bytes):
         uint32 magic      = 0x54464b4d ("TFKM" - TFK Model)
         uint32 version    = 1
         uint32 scale      = 4
         uint32 num_feats  = 48
         uint32 num_blocks = 6
         uint32 num_layers = N
         uint32 total_floats
         uint32 reserved
       Followed by:
         For each Conv2D layer:
           uint32 in_c, uint32 out_c, uint32 ksize (3)
           float32 weights [out_c * in_c * 3 * 3]
           float32 biases  [out_c]
    """
    model.eval().cpu()
    layers = []

    # 1. Collect all Conv2D layers in forward order
    layers.append(("head", model.head))
    for i, b in enumerate(model.body):
        layers.append((f"body_{i}_c1", b.c1))
        layers.append((f"body_{i}_c2", b.c2))
    layers.append(("body_conv", model.body_conv))

    if scale == 4:
        layers.append(("up1", model.up1))
        layers.append(("up2", model.up2))
    elif scale == 2:
        layers.append(("up1", model.up1))
    layers.append(("tail", model.tail))

    total_floats = 0
    for name, conv in layers:
        w_cnt = conv.weight.numel()
        b_cnt = conv.bias.numel()
        total_floats += (w_cnt + b_cnt)

    with open(out_path, "wb") as f:
        # 32-byte header
        magic = 0x54464b4d
        hdr = struct.pack("<8I", magic, 1, scale, num_feats, num_blocks, len(layers), total_floats, 0)
        f.write(hdr)

        for name, conv in layers:
            w = conv.weight.detach().numpy().astype(np.float32) # [out_c, in_c, 3, 3]
            b = conv.bias.detach().numpy().astype(np.float32)   # [out_c]
            out_c, in_c, kh, kw = w.shape

            layer_hdr = struct.pack("<3I", in_c, out_c, kh)
            f.write(layer_hdr)
            f.write(w.tobytes())
            f.write(b.tobytes())

    print(f"[Export] Successfully wrote {len(layers)} Conv layers ({total_floats * 4 / 1024:.1f} KB) -> {out_path}")


# ==============================================================================
# 6. Training Routine
# ==============================================================================

def train(args):
    if not HAS_TORCH:
        print("Error: PyTorch is required to run training. Install via: pip install torch torchvision")
        return

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    print(f"[Training] Using device: {device} ({torch.cuda.get_device_name(0) if torch.cuda.is_available() else 'CPU'})")

    dataset = PoP2008Dataset(args.data_dir, hr_patch_size=args.patch_size, scale=args.scale, max_samples=args.samples)
    dataloader = DataLoader(dataset, batch_size=args.batch_size, shuffle=True, num_workers=0, pin_memory=True)

    netG = TFKDetailNet(scale=args.scale, num_feats=args.feats, num_blocks=args.blocks).to(device)
    netD = PatchDiscriminator().to(device)
    percep_loss = VGGFeatureLoss(device)

    optG = torch.optim.Adam(netG.parameters(), lr=args.lr, betas=(0.9, 0.999))
    optD = torch.optim.Adam(netD.parameters(), lr=args.lr * 0.5, betas=(0.9, 0.999))

    print(f"[Training] Starting {args.epochs} epochs. Generator parameters: {sum(p.numel() for p in netG.parameters()):,}")

    # Preview sample images
    preview_names = [
        "actor__hero__prince__prince1.png",
        "environment__desert__d_sand_01.png",
        "environment__jersalem__j_frise_rempart_01.png"
    ]
    preview_imgs = []
    for pn in preview_names:
        p_path = os.path.join(os.path.dirname(__file__), "..", "extracted", "images", "textures_3d", pn)
        if os.path.exists(p_path):
            d = np.fromfile(p_path, dtype=np.uint8)
            im = cv2.imdecode(d, cv2.IMREAD_COLOR)
            if im is not None:
                im = cv2.cvtColor(im, cv2.COLOR_BGR2RGB)
                preview_imgs.append((pn, im))

    for epoch in range(1, args.epochs + 1):
        netG.train()
        netD.train()
        total_loss_G, total_loss_D = 0.0, 0.0

        for i, (lr, base, hr) in enumerate(dataloader):
            lr, base, hr = lr.to(device), base.to(device), hr.to(device)

            # ---------------- Train Discriminator ----------------
            optD.zero_grad()
            sr = netG(lr, base)
            pred_real = netD(hr)
            pred_fake = netD(sr.detach())
            loss_d = F.binary_cross_entropy_with_logits(pred_real, torch.ones_like(pred_real)) + \
                     F.binary_cross_entropy_with_logits(pred_fake, torch.zeros_like(pred_fake))
            loss_d.backward()
            optD.step()

            # ---------------- Train Generator ----------------
            optG.zero_grad()
            pred_fake = netD(sr)
            loss_adv = F.binary_cross_entropy_with_logits(pred_fake, torch.ones_like(pred_fake))
            loss_l1 = F.l1_loss(sr, hr)
            loss_percep = percep_loss(sr, hr)

            # Composite loss: Balance pixel fidelity, perceptual detail, and adversarial realism
            loss_g = loss_l1 + 0.1 * loss_percep + 0.005 * loss_adv
            loss_g.backward()
            optG.step()

            total_loss_G += loss_g.item()
            total_loss_D += loss_d.item()

        avg_g = total_loss_G / len(dataloader)
        avg_d = total_loss_D / len(dataloader)
        print(f"Epoch [{epoch:03d}/{args.epochs:03d}]  Loss G: {avg_g:.4f} (L1: {loss_l1.item():.4f}, Percep: {loss_percep.item():.4f}, Adv: {loss_adv.item():.4f}) | Loss D: {avg_d:.4f}", flush=True)

        # Generate side-by-side preview sheet every 5 epochs
        if (epoch % 5 == 0 or epoch == args.epochs) and preview_imgs:
            netG.eval()
            with torch.no_grad():
                rows = []
                for pn, img_rgb in preview_imgs:
                    h, w = img_rgb.shape[:2]
                    t_in = torch.from_numpy(img_rgb.transpose(2, 0, 1) / 255.0).float().unsqueeze(0).to(device)
                    base_np = cv2.resize(img_rgb, (w * args.scale, h * args.scale), interpolation=cv2.INTER_LANCZOS4)
                    t_base = torch.from_numpy(base_np.transpose(2, 0, 1) / 255.0).float().unsqueeze(0).to(device)
                    sr_t = netG(t_in, t_base)
                    sr_np = (sr_t.squeeze(0).permute(1, 2, 0).cpu().numpy() * 255.0).clip(0, 255).astype(np.uint8)

                    # Nearest 4x, Base Lanczos, Neural
                    near_np = cv2.resize(img_rgb, (w * args.scale, h * args.scale), interpolation=cv2.INTER_NEAREST)
                    row = np.concatenate([
                        cv2.cvtColor(near_np, cv2.COLOR_RGB2BGR),
                        cv2.cvtColor(base_np.astype(np.uint8), cv2.COLOR_RGB2BGR),
                        cv2.cvtColor(sr_np, cv2.COLOR_RGB2BGR)
                    ], axis=1)
                    # Resize row to standard width for display if needed
                    rows.append(row)

                if rows:
                    os.makedirs("scratch", exist_ok=True)
                    # Pad rows to equal width
                    max_w = max(r.shape[1] for r in rows)
                    padded_rows = []
                    for r in rows:
                        if r.shape[1] < max_w:
                            pad = np.zeros((r.shape[0], max_w - r.shape[1], 3), dtype=np.uint8)
                            padded_rows.append(np.concatenate([r, pad], axis=1))
                        else:
                            padded_rows.append(r)
                    preview_sheet = np.concatenate(padded_rows, axis=0)
                    cv2.imwrite(f"scratch/preview_epoch_{epoch:03d}.png", preview_sheet)
                    print(f"  [Preview] Saved scratch/preview_epoch_{epoch:03d}.png (Nearest | Lanczos | Neural)", flush=True)

        # Save checkpoint periodically
        if epoch % 10 == 0 or epoch == args.epochs:
            os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
            export_weights_binary(netG.to("cpu"), args.out, scale=args.scale, num_feats=args.feats, num_blocks=args.blocks)
            netG.to(device)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Train TFK HD Texture Remaster Model")
    parser.add_argument("--data_dir", required=True, help="Path to PoP 2008 extracted textures")
    parser.add_argument("--out", default=r"game\tfk_tex_model.bin", help="Output path for C++ binary model weights")
    parser.add_argument("--scale", type=int, default=4, help="Upscale factor (4 or 2)")
    parser.add_argument("--patch_size", type=int, default=128, help="High-res crop patch size")
    parser.add_argument("--batch_size", type=int, default=16, help="Batch size for training")
    parser.add_argument("--epochs", type=int, default=50, help="Number of training epochs")
    parser.add_argument("--samples", type=int, default=3000, help="Number of random crops sampled per epoch")
    parser.add_argument("--lr", type=float, default=2e-4, help="Learning rate")
    parser.add_argument("--feats", type=int, default=48, help="Number of intermediate feature channels")
    parser.add_argument("--blocks", type=int, default=6, help="Number of residual blocks")
    args = parser.parse_args()

    train(args)

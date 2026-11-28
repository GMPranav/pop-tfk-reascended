"""Prince of Persia: The Fallen King - Neural Audio Remaster Pipeline (Music)
Trains a compact, real-time 1D dilated convolutional neural network using authentic
Prince of Persia (2008) high-resolution stereo soundtrack recordings as ground truth,
degraded through an accurate Nintendo DS hardware simulation (IMA-ADPCM, 11kHz/22kHz mono).

Outputs:
1. High-fidelity enhanced stereo WAV files for all game BGM tracks (music_enhanced/)
2. Compact binary weights (tfk_audio_model.bin) for pure C inference in the PC launcher
"""

import os
import glob
import math
import struct
import argparse
import time
import numpy as np
import soundfile as sf
import scipy.signal

import torch
import torch.nn as nn
import torch.nn.functional as F
from torch.utils.data import Dataset, DataLoader

# ==============================================================================
# 1. Nintendo DS Hardware Audio Degradation Simulation
# ==============================================================================

INDEX_TABLE = np.array([-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8], dtype=np.int32)
STEP_TABLE = np.array([
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
], dtype=np.int32)

def simulate_ds_adpcm(mono_samples):
    """Encodes and decodes 1D float [-1, 1] audio through Nintendo DS 4-bit IMA-ADPCM."""
    pcm16 = np.clip(mono_samples * 32767.0, -32768, 32767).astype(np.int32)
    n = len(pcm16)
    out = np.empty(n, dtype=np.float32)
    pred = 0
    idx = 0
    
    for i in range(n):
        val = pcm16[i]
        step = STEP_TABLE[idx]
        diff = val - pred
        sign = 8 if diff < 0 else 0
        diff = abs(diff)
        
        nib = 0
        vpdiff = step >> 3
        if diff >= step:
            nib |= 4
            diff -= step
            vpdiff += step
        step >>= 1
        if diff >= step:
            nib |= 2
            diff -= step
            vpdiff += step
        step >>= 1
        if diff >= step:
            nib |= 1
            vpdiff += step
        nib |= sign
        
        if sign:
            pred -= vpdiff
        else:
            pred += vpdiff
        pred = max(-32768, min(32767, pred))
        idx = max(0, min(88, idx + INDEX_TABLE[nib]))
        out[i] = pred / 32768.0
        
    return out

def degrade_audio_ds(hr_stereo, target_sr=48000, ds_rates=[11141, 22767]):
    """Takes [2, N] float32 stereo audio at target_sr.
       Returns:
         lr_mono_resampled: [1, N] float32 degraded mono audio resampled back to target_sr
         hr_stereo: [2, N] float32 ground truth stereo audio
    """
    mono = 0.5 * (hr_stereo[0] + hr_stereo[1])
    ds_rate = int(np.random.choice(ds_rates))
    
    num_ds_samples = int(len(mono) * ds_rate / target_sr)
    if num_ds_samples < 64:
        return None, None
        
    ds_mono = scipy.signal.resample(mono, num_ds_samples)
    ds_adpcm = simulate_ds_adpcm(ds_mono)
    lr_resampled = scipy.signal.resample(ds_adpcm, len(mono)).astype(np.float32)
    
    return lr_resampled[np.newaxis, :], hr_stereo.astype(np.float32)

# ==============================================================================
# 2. Dataset: High-Resolution Prince of Persia 2008 Stereo Soundtrack
# ==============================================================================

class PoPSoundtrackDataset(Dataset):
    def __init__(self, soundtrack_dir, target_sr=48000, clip_duration=2.0, num_samples=1000):
        self.target_sr = target_sr
        self.clip_len = int(target_sr * clip_duration)
        self.num_samples = num_samples
        
        files = sorted(glob.glob(os.path.join(soundtrack_dir, "*.mp3")))
        if not files:
            raise FileNotFoundError(f"No soundtrack MP3 files found in {soundtrack_dir}")
        print(f"[Dataset] Loading {len(files)} reference Prince of Persia stereo tracks into memory...")
        
        # Load up to 30 tracks for great diversity
        self.raw_tracks = []
        for f in files[:35]:
            try:
                data, sr = sf.read(f, dtype='float32')
                if len(data.shape) == 2 and data.shape[1] == 2:
                    self.raw_tracks.append((data.T, sr)) # [2, N]
            except Exception:
                continue
                
        print(f"[Dataset] Loaded {len(self.raw_tracks)} tracks. Pre-generating {num_samples} training pairs...")
        t0 = time.time()
        
        self.lr_list = []
        self.hr_list = []
        
        for _ in range(num_samples):
            track_data, sr = self.raw_tracks[np.random.randint(len(self.raw_tracks))]
            raw_len = int(self.clip_len * sr / target_sr)
            if track_data.shape[1] <= raw_len:
                continue
            start = np.random.randint(0, track_data.shape[1] - raw_len)
            clip = track_data[:, start:start + raw_len]
            
            # Resample clip to target_sr (48 kHz)
            clip_48k = np.stack([
                scipy.signal.resample(clip[0], self.clip_len),
                scipy.signal.resample(clip[1], self.clip_len)
            ], axis=0).astype(np.float32)
            
            # Augment
            gain = np.random.uniform(0.6, 1.2)
            clip_48k *= gain
            
            lr, hr = degrade_audio_ds(clip_48k, target_sr=target_sr)
            if lr is not None:
                self.lr_list.append(torch.from_numpy(lr))
                self.hr_list.append(torch.from_numpy(hr))
                
        print(f"[Dataset] Prepared {len(self.lr_list)} training pairs in {time.time()-t0:.1f}s.")

    def __len__(self):
        return len(self.lr_list)

    def __getitem__(self, idx):
        return self.lr_list[idx], self.hr_list[idx]

# ==============================================================================
# 3. Model Architecture: Compact 1D Dilated Residual ConvNet
# ==============================================================================

class DilatedResidualBlock1D(nn.Module):
    def __init__(self, channels=32, kernel_size=5, dilation=1):
        super().__init__()
        pad = (kernel_size - 1) * dilation // 2
        self.conv1 = nn.Conv1d(channels, channels, kernel_size, padding=pad, dilation=dilation)
        self.act = nn.LeakyReLU(0.2, inplace=True)
        self.conv2 = nn.Conv1d(channels, channels, kernel_size, padding=pad, dilation=dilation)

    def forward(self, x):
        return x + self.conv2(self.act(self.conv1(x)))

class TFKMusicNet(nn.Module):
    """Ultra-lightweight 1D dilated network for pure C/AVX2 forward inference.
       Input:  [B, 1, T] - Degraded DS mono audio resampled to target_sr.
       Output: [B, 2, T] - Pristine Full-bandwidth Left and Right channels.
    """
    def __init__(self, channels=32, num_blocks=6):
        super().__init__()
        self.channels = channels
        self.num_blocks = num_blocks
        
        # 1. Head: 1 -> channels
        self.head = nn.Conv1d(1, channels, kernel_size=7, padding=3)
        self.head_act = nn.LeakyReLU(0.2, inplace=True)
        
        # 2. Core: Dilated Residual Blocks (dilations: 1, 2, 4, 8, 16, 32)
        dilations = [2 ** (i % 6) for i in range(num_blocks)]
        self.blocks = nn.ModuleList([
            DilatedResidualBlock1D(channels=channels, kernel_size=5, dilation=d)
            for d in dilations
        ])
        
        # 3. Tail: channels -> 2 (Channel 0: Mid harmonic residual, Channel 1: Side stereo)
        self.tail = nn.Conv1d(channels, 2, kernel_size=7, padding=3)
        
        nn.init.normal_(self.tail.weight, std=0.01)
        nn.init.zeros_(self.tail.bias)

    def forward(self, x):
        feat = self.head_act(self.head(x))
        for block in self.blocks:
            feat = block(feat)
        out = self.tail(feat) # [B, 2, T]
        
        delta_mid = out[:, 0:1, :]
        side      = out[:, 1:2, :]
        
        # Mid = original base + learned high-frequency harmonic extension
        mid = x + delta_mid
        
        # Stereo reconstruction: L = Mid + Side, R = Mid - Side
        left  = mid + side
        right = mid - side
        
        return torch.cat([left, right], dim=1)

# ==============================================================================
# 4. Multi-Scale STFT and Stereo Loss
# ==============================================================================

class MultiScaleSTFTLoss(nn.Module):
    def __init__(self, fft_sizes=[512, 1024, 2048], hop_sizes=[128, 256, 512], win_sizes=[512, 1024, 2048]):
        super().__init__()
        self.fft_sizes = fft_sizes
        self.hop_sizes = hop_sizes
        self.win_sizes = win_sizes

    def forward(self, pred, target):
        loss = 0.0
        B, C, T = pred.shape
        p_flat = pred.view(B * C, T)
        t_flat = target.view(B * C, T)
        
        for fs, hs, ws in zip(self.fft_sizes, self.hop_sizes, self.win_sizes):
            window = torch.hann_window(ws, device=pred.device)
            P = torch.stft(p_flat, n_fft=fs, hop_length=hs, win_length=ws, window=window, return_complex=True)
            T_mag = torch.stft(t_flat, n_fft=fs, hop_length=hs, win_length=ws, window=window, return_complex=True)
            
            P_mag = torch.abs(P) + 1e-7
            T_mag = torch.abs(T_mag) + 1e-7
            
            sc = torch.norm(T_mag - P_mag, p='fro', dim=[-2, -1]) / (torch.norm(T_mag, p='fro', dim=[-2, -1]) + 1e-7)
            log_mag = F.l1_loss(torch.log(P_mag), torch.log(T_mag))
            loss = loss + sc.mean() + log_mag
            
        return loss

# ==============================================================================
# 5. Export Model to Flat Binary (for pure C runtime in Launcher)
# ==============================================================================

MODEL_MAGIC = 0x414b4654 # "TFKA" (TFK Audio)

def export_model_binary(model, out_path):
    """Exports model weights to flat binary file for pc/audioneural.c."""
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    model.eval().cpu()
    
    layers = []
    layers.append(model.head)
    for b in model.blocks:
        layers.append(b.conv1)
        layers.append(b.conv2)
    layers.append(model.tail)
    
    total_floats = sum(l.weight.numel() + l.bias.numel() for l in layers)
    
    with open(out_path, "wb") as f:
        hdr = struct.pack("<8I", MODEL_MAGIC, 1, model.channels, model.num_blocks, len(layers), total_floats, 0, 0)
        f.write(hdr)
        
        for l in layers:
            out_c, in_c, ksize = l.weight.shape
            dilation = l.dilation[0]
            l_hdr = struct.pack("<4I", in_c, out_c, ksize, dilation)
            f.write(l_hdr)
            
            w_bytes = l.weight.detach().numpy().astype(np.float32).tobytes()
            b_bytes = l.bias.detach().numpy().astype(np.float32).tobytes()
            f.write(w_bytes)
            f.write(b_bytes)
            
    print(f"[Export] Saved flat binary model ({total_floats * 4 / 1024:.1f} KB) -> {out_path}")

def load_model_binary(model, bin_path, device='cpu'):
    """Loads weights from flat binary into TFKMusicNet."""
    with open(bin_path, "rb") as f:
        hdr_data = f.read(32)
        magic, ver, ch, n_blocks, n_layers, total_floats, _, _ = struct.unpack("<8I", hdr_data)
        assert magic == MODEL_MAGIC, f"Invalid model magic: {hex(magic)}"
        
        layers = []
        layers.append(model.head)
        for b in model.blocks:
            layers.append(b.conv1)
            layers.append(b.conv2)
        layers.append(model.tail)
        assert len(layers) == n_layers, f"Layer count mismatch: {len(layers)} vs {n_layers}"
        
        for l in layers:
            l_hdr = f.read(16)
            in_c, out_c, ksize, dilation = struct.unpack("<4I", l_hdr)
            w_size = out_c * in_c * ksize * 4
            b_size = out_c * 4
            w_bytes = f.read(w_size)
            b_bytes = f.read(b_size)
            
            w_np = np.frombuffer(w_bytes, dtype=np.float32).reshape(out_c, in_c, ksize)
            b_np = np.frombuffer(b_bytes, dtype=np.float32)
            
            l.weight.data.copy_(torch.from_numpy(w_np))
            l.bias.data.copy_(torch.from_numpy(b_np))
            
    model.to(device).eval()
    print(f"[Model] Successfully loaded {total_floats} weights from {bin_path}")
    return model

# ==============================================================================
# 6. Enhancement Function (Processes TFK game music)
# ==============================================================================

def enhance_music_tracks(model, music_dir, out_dir, target_sr=48000, stereo_width=10.0, device='cuda'):
    os.makedirs(out_dir, exist_ok=True)
    model.to(device).eval()
    
    music_files = glob.glob(os.path.join(music_dir, "*.wav"))
    music_files.sort(key=lambda f: os.path.getsize(f), reverse=True)
    
    print(f"\n========================================================")
    print(f" REMASTERING TFK MUSIC TRACKS ({len(music_files)} files) ")
    print(f" Stereo Width Factor: {stereo_width:.1f}x")
    print(f" Output folder: {out_dir}")
    print(f"========================================================")
    
    enhanced_count = 0
    t0 = time.time()
    
    with torch.no_grad():
        for wav_path in music_files:
            fname = os.path.basename(wav_path)
            data, sr = sf.read(wav_path, dtype='float32')
            
            # Skip tiny dummy stubs (under 1 second)
            if len(data) < sr * 1.0:
                continue
                
            if len(data.shape) > 1:
                data = data[:, 0]
                
            orig_dur = len(data) / sr
            num_samples = int(len(data) * target_sr / sr)
            resampled = scipy.signal.resample(data, num_samples).astype(np.float32)
            
            # Process in 10-second chunks with 0.5s overlap
            chunk_size = target_sr * 10
            pad = target_sr // 2
            
            out_stereo = np.zeros((2, num_samples), dtype=np.float32)
            
            for start in range(0, num_samples, chunk_size):
                end = min(start + chunk_size, num_samples)
                c_start = max(0, start - pad)
                c_end = min(num_samples, end + pad)
                
                chunk = resampled[c_start:c_end]
                inp = torch.from_numpy(chunk[np.newaxis, np.newaxis, :]).to(device)
                
                feat = model.head_act(model.head(inp))
                for block in model.blocks:
                    feat = block(feat)
                raw_out = model.tail(feat)
                
                delta_mid = raw_out[:, 0:1, :]
                side      = raw_out[:, 1:2, :] * stereo_width
                
                mid   = inp + delta_mid
                left  = mid + side
                right = mid - side
                pred  = torch.cat([left, right], dim=1).cpu().numpy()[0]
                
                valid_start = start - c_start
                valid_end = valid_start + (end - start)
                out_stereo[:, start:end] = pred[:, valid_start:valid_end]
                
            peak = np.max(np.abs(out_stereo))
            if peak > 0.98:
                out_stereo = out_stereo * (0.95 / peak)
                
            out_wav_path = os.path.join(out_dir, f"{os.path.splitext(fname)[0]}_remastered_stereo.wav")
            sf.write(out_wav_path, out_stereo.T, target_sr, subtype='PCM_16')
            
            # Compute stereo correlation metric
            corr = np.corrcoef(out_stereo[0], out_stereo[1])[0, 1]
            enhanced_count += 1
            print(f"  Enhanced: {fname:15s} ({orig_dur:5.1f}s, {sr}Hz Mono -> 48000Hz Stereo | LR Corr: {corr:.3f})")
            
    elapsed = time.time() - t0
    print("========================================================")
    print(f" Enhanced {enhanced_count} tracks in {elapsed:.2f} seconds.")
    print("========================================================\n")

# ==============================================================================
# 7. Main Training Routine
# ==============================================================================

def main():
    parser = argparse.ArgumentParser(description="TFK Neural Audio Remaster Pipeline")
    parser.add_argument("--soundtrack_dir", help="folder with your Prince of Persia (2008) soundtrack (needed for training)")
    parser.add_argument("--music_dir", default=r"extracted\export\audio\music")
    parser.add_argument("--out_dir", default=r"extracted\export\audio\music_enhanced")
    parser.add_argument("--model_out", default=r"game\tfk_audio_model.bin")
    parser.add_argument("--epochs", type=int, default=10)
    parser.add_argument("--batch_size", type=int, default=16)
    parser.add_argument("--lr", type=float, default=1e-3)
    parser.add_argument("--stereo_width", type=float, default=10.0, help="Stereo widening scale factor")
    parser.add_argument("--device", default="cuda" if torch.cuda.is_available() else "cpu")
    parser.add_argument("--only_enhance", action="store_true", help="Skip training and run enhancement with existing binary model")
    args = parser.parse_args()

    print(f"[Init] Using compute device: {args.device}")
    
    model = TFKMusicNet(channels=32, num_blocks=6).to(args.device)
    total_params = sum(p.numel() for p in model.parameters())
    print(f"[Model] TFKMusicNet instantiated: {total_params:,} parameters ({total_params*4/1024:.1f} KB)")
    
    if args.only_enhance or os.path.exists(args.model_out):
        if os.path.exists(args.model_out):
            print(f"[Init] Found existing model at {args.model_out}. Loading weights...")
            load_model_binary(model, args.model_out, device=args.device)
            enhance_music_tracks(model, args.music_dir, args.out_dir, target_sr=48000, stereo_width=args.stereo_width, device=args.device)
            return

    if not args.soundtrack_dir:
        parser.error("training needs --soundtrack_dir")

    # 1. Dataset & DataLoader
    dataset = PoPSoundtrackDataset(args.soundtrack_dir, target_sr=48000, clip_duration=2.0, num_samples=1000)
    dataloader = DataLoader(dataset, batch_size=args.batch_size, shuffle=True, num_workers=0)

    # 2. Model & Optimiser
    model = TFKMusicNet(channels=32, num_blocks=6).to(args.device)
    total_params = sum(p.numel() for p in model.parameters())
    print(f"[Model] TFKMusicNet instantiated: {total_params:,} parameters ({total_params*4/1024:.1f} KB)")
    
    optim = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=1e-4)
    scheduler = torch.optim.lr_scheduler.CosineAnnealingLR(optim, T_max=args.epochs)
    stft_loss_fn = MultiScaleSTFTLoss().to(args.device)

    # 3. Training Loop
    print("\n--- Starting Neural Audio Training ---")
    model.train()
    for epoch in range(1, args.epochs + 1):
        epoch_loss = 0.0
        t_start = time.time()
        for lr_mono, hr_stereo in dataloader:
            lr_mono = lr_mono.to(args.device)
            hr_stereo = hr_stereo.to(args.device)
            
            optim.zero_grad()
            pred_stereo = model(lr_mono)
            
            loss_stft = stft_loss_fn(pred_stereo, hr_stereo)
            loss_l1 = F.l1_loss(pred_stereo, hr_stereo)
            loss = loss_stft + 5.0 * loss_l1
            
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
            optim.step()
            
            epoch_loss += loss.item()
            
        scheduler.step()
        avg_loss = epoch_loss / len(dataloader)
        ep_time = time.time() - t_start
        print(f"  Epoch [{epoch:2d}/{args.epochs:2d}] Loss: {avg_loss:.4f} (STFT+L1) | Time: {ep_time:.1f}s | LR: {scheduler.get_last_lr()[0]:.6f}")

    # 4. Export binary weights for PC port pure C engine
    export_model_binary(model, args.model_out)

    # 5. Enhance the actual TFK extracted music tracks
    enhance_music_tracks(model, args.music_dir, args.out_dir, target_sr=48000, device=args.device)

if __name__ == '__main__':
    main()

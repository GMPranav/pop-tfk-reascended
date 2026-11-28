import os
import sys
import soundfile as sf
import numpy as np
import librosa
import torchaudio
import torch

tfk_dir = r"D:\Extracted Game OST\Prince of Persia Series\TFK"
ost_dir = r"D:\Game Stuff\Goodies\GOG Goodies\2k8\pop_2008_soundtrack\soundtrack"
out_dir = r"scratch/matched_trims"
os.makedirs(out_dir, exist_ok=True)

SR = 11025

# 1. Pre-index all OST tracks: extract chroma
ost_files = [f for f in os.listdir(ost_dir) if f.endswith('.mp3')]
print(f"Indexing {len(ost_files)} OST files...", flush=True)

ost_db = []
for f in ost_files:
    p = os.path.join(ost_dir, f)
    try:
        y, _ = librosa.load(p, sr=SR)
        ch = librosa.feature.chroma_cqt(y=y, sr=SR)
        ch = ch / (np.linalg.norm(ch, axis=0, keepdims=True) + 1e-6)
        ost_db.append({'name': f, 'path': p, 'chroma': ch, 'dur': len(y)/SR})
    except Exception:
        pass

# Add Final_Boss_Clean
try:
    p = os.path.join(tfk_dir, 'Final_Boss_Clean.mp3')
    y, _ = librosa.load(p, sr=SR)
    ch = librosa.feature.chroma_cqt(y=y, sr=SR)
    ch = ch / (np.linalg.norm(ch, axis=0, keepdims=True) + 1e-6)
    ost_db.append({'name': 'Final_Boss_Clean.mp3', 'path': p, 'chroma': ch, 'dur': len(y)/SR})
except Exception:
    pass

print(f"Indexed {len(ost_db)} OST entries.", flush=True)

# 2. Match each TFK track
tfk_files = [f for f in os.listdir(tfk_dir) if f.endswith('.wav')]
tfk_files.sort()

# Manual overrides for confirmed tracks
overrides = {
    'Main.wav': ('Prince of Persia soundtrack - 05 Main theme.mp3', 0.0),
    'Final_Boss.wav': ('Final_Boss_Clean.mp3', 0.0),
}

summary = []

for tfk_name in tfk_files:
    p_tfk = os.path.join(tfk_dir, tfk_name)
    base_slug = os.path.splitext(tfk_name)[0].replace(' ', '_')
    try:
        y_ds, sr_ds = sf.read(p_tfk)
        ds_dur = len(y_ds) / sr_ds
        if len(y_ds.shape) > 1:
            y_ds_mono = y_ds[:, 0]
        else:
            y_ds_mono = y_ds
            
        if tfk_name in overrides:
            best_ost_name, best_offset_sec = overrides[tfk_name]
            best_entry = next(e for e in ost_db if e['name'] == best_ost_name)
            best_score = 1.0
        else:
            # Extract chroma for DS audio
            y_ds_11k = librosa.resample(y_ds_mono, orig_sr=sr_ds, target_sr=SR)
            ch_ds = librosa.feature.chroma_cqt(y=y_ds_11k, sr=SR)
            ch_ds = ch_ds / (np.linalg.norm(ch_ds, axis=0, keepdims=True) + 1e-6)
            
            best_score = -1.0
            best_entry = None
            best_offset_sec = 0.0
            
            for entry in ost_db:
                if entry['dur'] < ds_dur * 0.7:
                    continue
                ch_ost = entry['chroma']
                # Cross-correlate chroma sequence
                min_cols = min(ch_ds.shape[1], ch_ost.shape[1])
                # Windowed correlation across time offsets
                hop_dur = 512 / SR
                max_shifts = ch_ost.shape[1] - ch_ds.shape[1]
                if max_shifts <= 0:
                    score = np.mean(np.sum(ch_ds[:, :min_cols] * ch_ost[:, :min_cols], axis=0))
                    shift = 0
                else:
                    # Sample every 2 frames for speed
                    scores = []
                    shifts = list(range(0, max_shifts, 2))
                    for s in shifts:
                        sim = np.mean(np.sum(ch_ds * ch_ost[:, s:s+ch_ds.shape[1]], axis=0))
                        scores.append(sim)
                    best_idx = np.argmax(scores)
                    score = scores[best_idx]
                    shift = shifts[best_idx]
                    
                if score > best_score:
                    best_score = score
                    best_entry = entry
                    best_offset_sec = shift * hop_dur
                    
        # Now load full studio master and trim
        ost_full, ost_sr = sf.read(best_entry['path'])
        if len(ost_full.shape) == 1:
            ost_full = np.stack([ost_full, ost_full], axis=1)
            
        start_samp = int(best_offset_sec * ost_sr)
        end_samp = min(len(ost_full), start_samp + int(ds_dur * ost_sr))
        clip_ost = ost_full[start_samp:end_samp]
        
        # Resample DS to match OST SR
        ds_t = torch.from_numpy(y_ds_mono).float().unsqueeze(0)
        ds_resampled = torchaudio.functional.resample(ds_t, sr_ds, ost_sr).squeeze().numpy()
        
        min_len = min(len(ds_resampled), len(clip_ost))
        clip_ds = ds_resampled[:min_len]
        clip_ost = clip_ost[:min_len]
        
        # Normalize
        peak_ds = np.max(np.abs(clip_ds))
        if peak_ds > 0: clip_ds = clip_ds * (0.8 / peak_ds)
        peak_ost = np.max(np.abs(clip_ost))
        if peak_ost > 0: clip_ost = clip_ost * (0.8 / peak_ost)
        
        # 1. Left = DS, Right = OST
        lr_track = np.stack([clip_ds, np.mean(clip_ost, axis=1)], axis=1)
        lr_path = os.path.join(out_dir, f"{base_slug}_LeftDS_RightOST.wav")
        sf.write(lr_path, lr_track, ost_sr, subtype='PCM_16')
        
        # 2. AB Switch track (alternates every 5 seconds)
        ab_track = np.zeros_like(clip_ost)
        switch = int(5.0 * ost_sr)
        pos = 0
        use_ds = True
        while pos < min_len:
            end_pos = min(min_len, pos + switch)
            if use_ds:
                ab_track[pos:end_pos, 0] = clip_ds[pos:end_pos]
                ab_track[pos:end_pos, 1] = clip_ds[pos:end_pos]
            else:
                ab_track[pos:end_pos] = clip_ost[pos:end_pos]
            use_ds = not use_ds
            pos = end_pos
            
        ab_path = os.path.join(out_dir, f"{base_slug}_AB_switch.wav")
        sf.write(ab_path, ab_track, ost_sr, subtype='PCM_16')
        
        summary.append({
            'name': tfk_name,
            'slug': base_slug,
            'dur': ds_dur,
            'ost': best_entry['name'],
            'offset': best_offset_sec,
            'score': best_score,
            'lr_path': lr_path,
            'ab_path': ab_path
        })
        print(f"[{len(summary)}/29] {tfk_name:20} -> {best_entry['name']:35} | offset={best_offset_sec:6.2f}s (sim={best_score:.3f})", flush=True)
        
    except Exception as e:
        print(f"Error {tfk_name}: {e}", flush=True)

import json
with open('scratch/matched_trims_summary.json', 'w') as f:
    json.dump(summary, f, indent=2)

print("\n--- ALL ROBUST TRIMS COMPLETE ---", flush=True)

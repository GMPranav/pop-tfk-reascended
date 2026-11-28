import os
import sys
import soundfile as sf
import numpy as np
import scipy.signal
import torchaudio
import torch

tfk_dir = r"D:\Extracted Game OST\Prince of Persia Series\TFK"
ost_dir = r"D:\Game Stuff\Goodies\GOG Goodies\2k8\pop_2008_soundtrack\soundtrack"
out_dir = r"scratch/matched_trims"
os.makedirs(out_dir, exist_ok=True)

TARGET_SR = 8000

# 1. Index OST tracks
ost_files = [f for f in os.listdir(ost_dir) if f.endswith('.mp3')]
# Also add Final_Boss_Clean.mp3
extra_masters = [os.path.join(tfk_dir, 'Final_Boss_Clean.mp3')]

print(f"Preloading {len(ost_files)} OST files...", flush=True)

ost_db = []
for f in ost_files:
    p = os.path.join(ost_dir, f)
    try:
        data, sr = sf.read(p)
        dur = len(data) / sr
        # Mono downsampled for fast cross-correlation
        if len(data.shape) > 1:
            mono = np.mean(data, axis=1)
        else:
            mono = data
        step = max(1, int(sr / TARGET_SR))
        mono_ds = mono[::step].astype(np.float32)
        norm = np.linalg.norm(mono_ds)
        if norm > 0:
            mono_ds = mono_ds / norm
        ost_db.append({'name': f, 'path': p, 'data': data, 'sr': sr, 'dur': dur, 'sig_8k': mono_ds})
    except Exception as e:
        pass

# Add Final_Boss_Clean
try:
    p = os.path.join(tfk_dir, 'Final_Boss_Clean.mp3')
    data, sr = sf.read(p)
    dur = len(data) / sr
    mono = np.mean(data, axis=1) if len(data.shape) > 1 else data
    step = max(1, int(sr / TARGET_SR))
    mono_ds = mono[::step].astype(np.float32)
    norm = np.linalg.norm(mono_ds)
    if norm > 0: mono_ds = mono_ds / norm
    ost_db.append({'name': 'Final_Boss_Clean.mp3', 'path': p, 'data': data, 'sr': sr, 'dur': dur, 'sig_8k': mono_ds})
except Exception:
    pass

print(f"Loaded {len(ost_db)} OST entries.", flush=True)

# 2. Get all TFK WAV files
tfk_files = [f for f in os.listdir(tfk_dir) if f.endswith('.wav')]
tfk_files.sort()

# Pre-known direct matches to guide search
known_matches = {
    'Main.wav': 'Prince of Persia soundtrack - 05 Main theme.mp3',
    'Final_Boss.wav': 'Final_Boss_Clean.mp3',
}

results = []

for tfk_name in tfk_files:
    p_tfk = os.path.join(tfk_dir, tfk_name)
    try:
        ds_data, ds_sr = sf.read(p_tfk)
        ds_dur = len(ds_data) / ds_sr
        if len(ds_data.shape) > 1:
            ds_mono = ds_data[:, 0]
        else:
            ds_mono = ds_data
            
        step = max(1, int(ds_sr / TARGET_SR))
        ds_sig = ds_mono[::step].astype(np.float32)
        norm = np.linalg.norm(ds_sig)
        if norm > 0:
            ds_sig = ds_sig / norm
            
        # Target OST pool
        if tfk_name in known_matches:
            target_ost_list = [e for e in ost_db if e['name'] == known_matches[tfk_name]]
        else:
            target_ost_list = ost_db
            
        best_score = -1.0
        best_entry = None
        best_offset_sec = 0.0
        
        for ost_entry in target_ost_list:
            if ost_entry['dur'] < ds_dur * 0.7:
                continue
            c_sig = ost_entry['sig_8k']
            # Cross correlation via fftconvolve
            if len(c_sig) >= len(ds_sig):
                corr = scipy.signal.fftconvolve(c_sig, ds_sig[::-1], mode='valid')
                max_idx = np.argmax(np.abs(corr))
                score = float(np.abs(corr[max_idx]))
                offset_sec = max_idx / TARGET_SR
            else:
                corr = scipy.signal.fftconvolve(ds_sig, c_sig[::-1], mode='valid')
                max_idx = np.argmax(np.abs(corr))
                score = float(np.abs(corr[max_idx]))
                offset_sec = 0.0
                
            if score > best_score:
                best_score = score
                best_entry = ost_entry
                best_offset_sec = offset_sec
                
        # Now create the trimmed master
        ost_data_full = best_entry['data']
        ost_sr_full = best_entry['sr']
        
        start_sample = int(best_offset_sec * ost_sr_full)
        needed_samples = int(ds_dur * ost_sr_full)
        end_sample = min(len(ost_data_full), start_sample + needed_samples)
        
        trimmed_ost = ost_data_full[start_sample:end_sample]
        if len(trimmed_ost.shape) == 1:
            trimmed_ost = np.stack([trimmed_ost, trimmed_ost], axis=1)
            
        # Resample DS to match OST SR
        ds_t = torch.from_numpy(ds_mono).float().unsqueeze(0)
        ds_resampled = torchaudio.functional.resample(ds_t, ds_sr, ost_sr_full).squeeze().numpy()
        
        min_len = min(len(ds_resampled), len(trimmed_ost))
        clip_ds = ds_resampled[:min_len]
        clip_ost = trimmed_ost[:min_len]
        
        # Normalize
        peak_ds = np.max(np.abs(clip_ds))
        if peak_ds > 0: clip_ds = clip_ds * (0.8 / peak_ds)
        peak_ost = np.max(np.abs(clip_ost))
        if peak_ost > 0: clip_ost = clip_ost * (0.8 / peak_ost)
        
        # 1. Left = DS, Right = Trimmed OST
        lr_track = np.stack([clip_ds, np.mean(clip_ost, axis=1)], axis=1)
        base_slug = os.path.splitext(tfk_name)[0].replace(' ', '_')
        lr_path = os.path.join(out_dir, f"{base_slug}_LR_compare.wav")
        sf.write(lr_path, lr_track, ost_sr_full, subtype='PCM_16')
        
        # 2. Trimmed OST Studio Master alone (full stereo)
        trim_path = os.path.join(out_dir, f"{base_slug}_OST_trimmed.wav")
        sf.write(trim_path, clip_ost, ost_sr_full, subtype='PCM_16')
        
        # 3. A/B switching track (every 6 seconds)
        ab_track = np.zeros_like(clip_ost)
        switch_len = int(6.0 * ost_sr_full)
        pos = 0
        use_ds = True
        while pos < min_len:
            end_pos = min(min_len, pos + switch_len)
            if use_ds:
                ab_track[pos:end_pos, 0] = clip_ds[pos:end_pos]
                ab_track[pos:end_pos, 1] = clip_ds[pos:end_pos]
            else:
                ab_track[pos:end_pos] = clip_ost[pos:end_pos]
            use_ds = not use_ds
            pos = end_pos
            
        ab_path = os.path.join(out_dir, f"{base_slug}_AB_switch.wav")
        sf.write(ab_path, ab_track, ost_sr_full, subtype='PCM_16')
        
        results.append({
            'tfk_name': tfk_name,
            'ds_dur': ds_dur,
            'ost_name': best_entry['name'],
            'offset_sec': best_offset_sec,
            'score': best_score,
            'lr_path': lr_path,
            'trim_path': trim_path,
            'ab_path': ab_path
        })
        print(f"Matched {tfk_name:20} -> {best_entry['name']:35} | offset={best_offset_sec:6.2f}s | corr={best_score:.3f}", flush=True)
        
    except Exception as e:
        print(f"Error processing {tfk_name}: {e}", flush=True)

# Save results JSON
import json
with open('scratch/matched_trims_results.json', 'w') as f:
    json.dump([{k: v for k, v in r.items() if not k.endswith('_data')} for r in results], f, indent=2)

print("\n--- ALL TRIMS GENERATED SUCCESSFULLY ---", flush=True)

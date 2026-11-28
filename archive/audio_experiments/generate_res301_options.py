import os, sys
import soundfile as sf
import numpy as np

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
preview_dir = r'scratch/res301_previews'
os.makedirs(preview_dir, exist_ok=True)

off = 1866317 # 38.8816s
target_len = 804979 # 16.770s (804979 frames at 48kHz)

layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    layers.append(d[off:off+target_len])

layers = np.array(layers) # shape (6, target_len)

# 1. L3 Solo Lead (boosted to standard level)
mix_l3 = layers[2]
peak = np.max(np.abs(mix_l3))
mix_l3 = (mix_l3 / peak * 0.90) if peak > 0 else mix_l3
stereo_l3 = np.column_stack([mix_l3, mix_l3])
sf.write(os.path.join(preview_dir, 'RESno301_L3_solo.wav'), stereo_l3.astype(np.float32), 48000, subtype='PCM_16')

# 2. L2 + L3 (Percussion + Lead)
# L3 is naturally quiet (peak 0.24, RMS 0.04), while L2 has peak 0.96.
# To balance lead and percussion nicely: boost L3 by ~2.5x
mix_l2_l3_l = layers[2] * 2.2 + layers[1] * 0.7
mix_l2_l3_r = layers[2] * 2.2 + layers[1] * 0.7
mix_l2_l3 = np.column_stack([mix_l2_l3_l, mix_l2_l3_r])
mix_l2_l3 = mix_l2_l3 / np.max(np.abs(mix_l2_l3)) * 0.90
sf.write(os.path.join(preview_dir, 'RESno301_L2_L3.wav'), mix_l2_l3.astype(np.float32), 48000, subtype='PCM_16')

# 3. L2 + L3 + L5 (Percussion + Lead + Rhythm) - Standard dynamic trio
mix_trio_l = layers[2] * 2.2 + layers[1] * 0.5 + layers[4] * 0.5
mix_trio_r = layers[2] * 2.2 + layers[1] * 0.5 + layers[4] * 0.5
mix_trio = np.column_stack([mix_trio_l, mix_trio_r])
mix_trio = mix_trio / np.max(np.abs(mix_trio)) * 0.90
sf.write(os.path.join(preview_dir, 'RESno301_L2_L3_L5.wav'), mix_trio.astype(np.float32), 48000, subtype='PCM_16')

# 4. L1 + L2 + L3 + L5 (Pad + Percussion + Lead + Rhythm) - Full arrangement with stereo width
# Panning: L1 slightly left, L5 slightly right, L3 center, L2 center
mix_full_l = layers[2] * 2.0 + layers[1] * 0.5 + layers[4] * 0.4 + layers[0] * 0.4
mix_full_r = layers[2] * 2.0 + layers[1] * 0.5 + layers[4] * 0.5 + layers[0] * 0.3
mix_full = np.column_stack([mix_full_l, mix_full_r])
mix_full = mix_full / np.max(np.abs(mix_full)) * 0.90
sf.write(os.path.join(preview_dir, 'RESno301_L1_L2_L3_L5.wav'), mix_full.astype(np.float32), 48000, subtype='PCM_16')

# 5. Fitted Stereo (Optimized weights matching DS original frequency profile)
w_L = np.array([0.05, 0.02, 2.05, 0.02, 0.01, 0.0])
w_R = np.array([0.03, 0.03, 2.14, 0.01, 0.01, 0.0])
fit_l = layers.T @ w_L
fit_r = layers.T @ w_R
fit = np.column_stack([fit_l, fit_r])
fit = fit / np.max(np.abs(fit)) * 0.90
sf.write(os.path.join(preview_dir, 'RESno301_fitted_stereo.wav'), fit.astype(np.float32), 48000, subtype='PCM_16')

print("All 5 preview options exported to scratch/res301_previews/")

# Now write the primary master to game/data/audio_hd/music_masters/Main_Dialouge_II_master.wav
# By default, use the rich L2+L3+L5 arrangement (Lead + Percussion + Rhythm) which matches Dialogue II
dst_master = r'game/data/audio_hd/music_masters/Main_Dialouge_II_master.wav'
sf.write(dst_master, mix_trio.astype(np.float32), 48000, subtype='PCM_16')
print(f"Updated {dst_master} (804,979 frames, 16.770s, 48kHz stereo)")

import os, sys
import soundfile as sf
import numpy as np
import scipy.signal

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
target_len = 804979
ref_48k = scipy.signal.resample(ref_data, target_len)
ref_mono = ref_48k.mean(axis=1) if ref_48k.ndim == 2 else ref_48k

layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    layers.append(d)
layers = np.array(layers)

base_idx = int(round(114.35 * 48000))

# Step 1: coarse search with step=200, downsampled by 50
best_corr = -1
best_off = None
best_w = None

for off in range(base_idx - 48000, base_idx + 48000, 200):
    seg = layers[:, off:off+target_len:50]
    A = seg.T
    b = ref_mono[::50]
    w, _, _, _ = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    c = np.corrcoef(pred, b)[0, 1]
    if c > best_corr:
        best_corr = c
        best_off = off
        best_w = w

print(f"Coarse (step 200): off={best_off} ({best_off/48000:.4f}s), corr={best_corr:.4f}")

# Step 2: medium search +/- 300 with step=10, downsampled by 10
best_off_coarse = best_off
for off in range(best_off_coarse - 300, best_off_coarse + 300, 10):
    seg = layers[:, off:off+target_len:10]
    A = seg.T
    b = ref_mono[::10]
    w, _, _, _ = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    c = np.corrcoef(pred, b)[0, 1]
    if c > best_corr:
        best_corr = c
        best_off = off
        best_w = w

print(f"Medium (step 10): off={best_off} ({best_off/48000:.5f}s), corr={best_corr:.4f}")

# Step 3: fine search +/- 15 with step=1, downsampled by 2
best_off_med = best_off
for off in range(best_off_med - 15, best_off_med + 15):
    seg = layers[:, off:off+target_len:2]
    A = seg.T
    b = ref_mono[::2]
    w, _, _, _ = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    c = np.corrcoef(pred, b)[0, 1]
    if c > best_corr:
        best_corr = c
        best_off = off
        best_w = w

# Final weights on full resolution
seg = layers[:, best_off:best_off+target_len]
w, _, _, _ = np.linalg.lstsq(seg.T, ref_mono, rcond=None)
pred = seg.T @ w
final_corr = np.corrcoef(pred, ref_mono)[0, 1]

print(f"\nExact Offset: {best_off} ({best_off/48000:.5f}s), Final Corr: {final_corr:.4f}")
print("Final Weights:", [f"L{i+1}: {weight:.4f}" for i, weight in enumerate(w)])

# Individual correlations at best offset
print("\nIndividual layer correlations:")
for i in range(6):
    c = np.corrcoef(layers[i, best_off:best_off+target_len], ref_mono)[0, 1]
    print(f"  Layer {i+1}: corr = {c:.4f}")

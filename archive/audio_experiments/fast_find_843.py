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

# Let's check offsets in range 1866000 to 1866600 step 10
best_corr = -1
best_off = None
best_w = None

for off in range(1866000, 1866600, 5):
    seg = layers[:, off:off+target_len]
    A = seg[:, ::100].T # downsample 100x for fast lstsq
    b = ref_mono[::100]
    w, _, _, _ = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    c = np.corrcoef(pred, b)[0, 1]
    if c > best_corr:
        best_corr = c
        best_off = off
        best_w = w

print(f"Best offset: {best_off} ({best_off/48000:.5f}s), corr: {best_corr:.4f}")
print("Weights:", [f"L{i+1}: {w:.4f}" for i, w in enumerate(best_w)])

# Fine search +/- 10 samples
for off in range(best_off - 10, best_off + 10):
    seg = layers[:, off:off+target_len]
    A = seg[:, ::10].T
    b = ref_mono[::10]
    w, _, _, _ = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    c = np.corrcoef(pred, b)[0, 1]
    if c > best_corr:
        best_corr = c
        best_off = off
        best_w = w

print(f"Refined offset: {best_off} ({best_off/48000:.5f}s), corr: {best_corr:.4f}")
print("Final Weights:", [f"L{i+1}: {w:.4f}" for i, w in enumerate(best_w)])

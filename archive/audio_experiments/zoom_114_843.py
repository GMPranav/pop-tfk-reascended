import os, sys
import soundfile as sf
import numpy as np
import scipy.signal

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
target_len = 804979 # 16.770s at 48k
ref_48k = scipy.signal.resample(ref_data, target_len)
ref_mono = ref_48k.mean(axis=1) if ref_48k.ndim == 2 else ref_48k

layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    layers.append(d)
layers = np.array(layers)

# Search around 114.35s = 5488800 samples +/- 48000 (1 second window)
base_idx = int(round(114.35 * 48000))

print(f"Searching around base_idx = {base_idx} ({base_idx/48000:.3f}s)...")

# Fast search at step=10
best_corr = -1
best_off = None
best_w = None

for off in range(base_idx - 48000, base_idx + 48000, 10):
    seg = layers[:, off:off+target_len]
    A = seg[:, ::20].T # downsampled 20x
    b = ref_mono[::20]
    w, _, _, _ = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    c = np.corrcoef(pred, b)[0, 1]
    if c > best_corr:
        best_corr = c
        best_off = off
        best_w = w

print(f"Best coarse offset: {best_off} ({best_off/48000:.5f}s), corr = {best_corr:.4f}")
print("Coarse weights:", [f"L{i+1}: {w:.4f}" for i, w in enumerate(best_w)])

# Fine search +/- 20 samples at full resolution (step=1)
for off in range(best_off - 20, best_off + 20):
    seg = layers[:, off:off+target_len]
    A = seg.T
    b = ref_mono
    w, _, _, _ = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    c = np.corrcoef(pred, b)[0, 1]
    if c > best_corr:
        best_corr = c
        best_off = off
        best_w = w

print(f"\nExact offset: {best_off} ({best_off/48000:.5f}s), corr = {best_corr:.4f}")
print("Final Weights:", [f"L{i+1}: {w:.4f}" for i, w in enumerate(best_w)])

# Also test individual layers correlation
print("\nIndividual layer correlations with ref_mono at exact offset:")
for i in range(6):
    c = np.corrcoef(layers[i, best_off:best_off+target_len], ref_mono)[0, 1]
    print(f"  Layer {i+1}: corr = {c:.4f}")

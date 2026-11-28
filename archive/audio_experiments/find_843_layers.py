import os, sys
import soundfile as sf
import numpy as np
import scipy.signal

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
# Target is 48kHz
target_len = 804979
ref_48k = scipy.signal.resample(ref_data, target_len)
ref_mono = ref_48k.mean(axis=1) if ref_48k.ndim == 2 else ref_48k

layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    layers.append(d)
layers = np.array(layers) # (6, N)

# Search offsets in a fine window around 1866300 +/- 48000 (1 second window)
base_idx = 1866300
search_range = range(base_idx - 24000, base_idx + 24000, 10)

best_err = 1e9
best_weights = None
best_offset = None
best_corr = -1

for off in search_range:
    if off < 0 or off + target_len > layers.shape[1]: continue
    # Extract segment of all 6 layers
    seg = layers[:, off:off+target_len] # (6, target_len)
    # Solve seg.T * w = ref_mono
    # Use downsampled for speed
    A = seg[:, ::10].T # (target_len/10, 6)
    b = ref_mono[::10]
    # Non-negative least squares or standard lstsq
    w, residuals, rank, s = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    corr = np.corrcoef(pred, b)[0, 1]
    if corr > best_corr:
        best_corr = corr
        best_weights = w
        best_offset = off

print(f"Rough search: best_offset={best_offset} ({best_offset/48000:.4f}s), corr={best_corr:.4f}")
print(f"Weights: {best_weights}")

# Fine search +/- 50 samples
fine_range = range(best_offset - 50, best_offset + 50)
for off in fine_range:
    seg = layers[:, off:off+target_len]
    A = seg.T
    b = ref_mono
    w, residuals, rank, s = np.linalg.lstsq(A, b, rcond=None)
    pred = A @ w
    corr = np.corrcoef(pred, b)[0, 1]
    if corr > best_corr:
        best_corr = corr
        best_weights = w
        best_offset = off

print(f"Fine search: best_offset={best_offset} ({best_offset/48000:.5f}s), corr={best_corr:.4f}")
print("Final Weights:", [f"L{i+1}: {w:.4f}" for i, w in enumerate(best_weights)])

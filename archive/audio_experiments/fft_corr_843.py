import os, sys
import soundfile as sf
import numpy as np
import scipy.signal

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
ref_mono = ref_data.mean(axis=1) if ref_data.ndim == 2 else ref_data

# Resample ref to 4000 Hz
target_sr = 4000
ref_4k = scipy.signal.resample(ref_mono, int(round(len(ref_mono) * target_sr / ref_sr)))

# Load layers and resample to 4000 Hz
layers_4k = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    d_4k = scipy.signal.resample(d, int(round(len(d) * target_sr / sr)))
    layers_4k.append(d_4k)

layers_4k = np.array(layers_4k) # (6, N)
sum_layers_4k = layers_4k.sum(axis=0)

print(f"Ref length at 4k: {len(ref_4k)}, Layers length at 4k: {layers_4k.shape[1]}")

# FFT correlation with each layer and sum
for i in range(6):
    corr = scipy.signal.correlate(layers_4k[i], ref_4k, mode='valid', method='fft')
    # compute running norm of layers_4k[i]
    k = np.ones(len(ref_4k))
    lay_pwr = scipy.signal.correlate(layers_4k[i]**2, k, mode='valid', method='fft')
    ref_norm = np.linalg.norm(ref_4k)
    norm = ref_norm * np.sqrt(np.maximum(lay_pwr, 1e-12))
    norm_corr = corr / norm
    top_indices = np.argsort(norm_corr)[-5:][::-1]
    print(f"\n--- Layer {i+1} top 5 matches ---")
    for idx in top_indices:
        t_sec = idx / target_sr
        print(f"  Offset: {t_sec:7.3f}s (idx {idx*12}), norm_corr = {norm_corr[idx]:.4f}")

# Also test sum of all layers
corr = scipy.signal.correlate(sum_layers_4k, ref_4k, mode='valid', method='fft')
k = np.ones(len(ref_4k))
lay_pwr = scipy.signal.correlate(sum_layers_4k**2, k, mode='valid', method='fft')
ref_norm = np.linalg.norm(ref_4k)
norm = ref_norm * np.sqrt(np.maximum(lay_pwr, 1e-12))
norm_corr = corr / norm
top_indices = np.argsort(norm_corr)[-5:][::-1]
print(f"\n--- SUM OF LAYERS top 5 matches ---")
for idx in top_indices:
    t_sec = idx / target_sr
    print(f"  Offset: {t_sec:7.3f}s (idx {idx*12}), norm_corr = {norm_corr[idx]:.4f}")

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
ref_norm = np.linalg.norm(ref_mono)

N = 7240825
fft_len = 8388608
ref_rev = ref_mono[::-1]
fft_ref = np.fft.rfft(ref_rev, n=fft_len)

all_peaks = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    fft_d = np.fft.rfft(d, n=fft_len)
    corr = np.fft.irfft(fft_d * fft_ref, n=fft_len)
    valid_corr = corr[len(ref_mono)-1 : N]
    
    d_sq = np.cumsum(np.concatenate([[0], d**2]))
    energy = d_sq[target_len:N+1] - d_sq[:N - target_len + 1]
    denom = ref_norm * np.sqrt(np.maximum(energy, 1e-12))
    norm_corr = valid_corr[:len(denom)] / denom
    
    # find top 5 peaks
    sorted_idx = np.argsort(norm_corr)[::-1]
    layer_peaks = []
    for idx in sorted_idx:
        if all(abs(idx - prev) > 48000 for prev in layer_peaks):
            layer_peaks.append(idx)
            all_peaks.append((norm_corr[idx], f"L{i}", idx, idx / 48000.0))
            if len(layer_peaks) == 5: break

all_peaks.sort(key=lambda x: x[0], reverse=True)
print("Top 20 peaks across all layers:")
for val, lay, idx, sec in all_peaks[:20]:
    print(f"  {lay} at {sec:7.3f}s (idx {idx:8d}): corr = {val:.4f}")

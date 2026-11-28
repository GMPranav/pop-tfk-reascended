import os, sys
import soundfile as sf
import numpy as np

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
import scipy.signal
target_len = 804979
ref_48k = scipy.signal.resample(ref_data, target_len)
ref_mono = ref_48k.mean(axis=1) if ref_48k.ndim == 2 else ref_48k

# Normalize ref
ref_norm = np.linalg.norm(ref_mono)
ref_reversed = ref_mono[::-1]

N = 7240825
fft_len = 8388608 # 2^23

fft_ref = np.fft.rfft(ref_reversed, n=fft_len)

for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    fft_d = np.fft.rfft(d, n=fft_len)
    corr = np.fft.irfft(fft_d * fft_ref, n=fft_len)
    # The valid correlation starts at index len(ref_mono)-1
    valid_corr = corr[len(ref_mono)-1 : N]
    
    # Compute running energy of d
    d_sq = np.cumsum(np.concatenate([[0], d**2]))
    # Energy in window of length target_len
    energy = d_sq[target_len:N+1] - d_sq[:N - target_len + 1]
    denom = ref_norm * np.sqrt(np.maximum(energy, 1e-12))
    norm_corr = valid_corr[:len(denom)] / denom
    
    best_idx = np.argmax(norm_corr)
    best_val = norm_corr[best_idx]
    best_time = best_idx / 48000.0
    print(f"Layer {i}: peak at {best_time:7.3f}s (sample {best_idx}), corr = {best_val:.4f}")
    
    # Top 3 peaks separated by at least 1 second
    sorted_indices = np.argsort(norm_corr)[::-1]
    peaks = []
    for idx in sorted_indices:
        if all(abs(idx - p[0]) > 48000 for p in peaks):
            peaks.append((idx, norm_corr[idx]))
            if len(peaks) == 3: break
    for idx, val in peaks:
        print(f"    top peak: {idx/48000:7.3f}s (sample {idx:8d}), corr = {val:.4f}")

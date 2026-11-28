import os, sys
import soundfile as sf
import numpy as np

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
off = 1866317
target_len = 804979

for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    seg = d[off:off+target_len]
    fft_seg = np.abs(np.fft.rfft(seg))
    freqs = np.fft.rfftfreq(len(seg), 1.0/sr)
    # dominant frequency
    dom_freq = freqs[np.argmax(fft_seg)]
    centroid = np.sum(freqs * fft_seg) / np.sum(fft_seg)
    print(f"Layer {i}: dominant freq = {dom_freq:.1f} Hz, centroid = {centroid:.1f} Hz")

import os, sys
import soundfile as sf
import numpy as np

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
off = 1866317 # 38.8816s
target_len = 804979 # 16.770s

print("Detailed inspection of WAV_843 layers between 38.88s and 55.65s:")
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    seg = d[off:off+target_len]
    print(f"Layer {i}: RMS = {np.sqrt(np.mean(seg**2)):.4f}, Peak = {np.max(np.abs(seg)):.4f}, non-zero% = {np.mean(np.abs(seg) > 1e-4)*100:.1f}%")

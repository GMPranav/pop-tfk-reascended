import os, sys
import soundfile as sf
import numpy as np

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
off = 1866317
n = 804979

ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'
ref_data, ref_sr = sf.read(ref_path)

import scipy.signal
ref_48k = scipy.signal.resample(ref_data, n)

layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    layers.append(d[off:off+n])

layers = np.array(layers)

# Let's inspect correlation with ref_48k L and R for combinations
combos = [
    ("L3 (Solo Lead)", [2]),
    ("L2+L3 (Percussion + Lead)", [1, 2]),
    ("L3+L5 (Lead + Rhythm)", [2, 4]),
    ("L2+L3+L5 (Perc + Lead + Rhythm)", [1, 2, 4]),
    ("L1+L3 (Pad + Lead)", [0, 2]),
    ("L1+L2+L3+L5 (Pad + Perc + Lead + Rhythm)", [0, 1, 2, 4]),
    ("L1+L2+L3+L4+L5+L6 (All Layers)", [0, 1, 2, 3, 4, 5]),
    ("L3+L4 (Lead + Bass)", [2, 3]),
    ("L2+L3+L4+L5 (Full except Pad/FX)", [1, 2, 3, 4]),
]

print(f"{'Combination':40s} | {'Corr vs Mono':12s} | {'Corr vs Left':12s} | {'Corr vs Right':12s}")
print("-" * 85)

ref_mono = ref_48k.mean(axis=1)

for name, idxs in combos:
    mix = np.sum(layers[idxs], axis=0)
    # normalize peak to 0.95
    peak = np.max(np.abs(mix))
    if peak > 0: mix = mix / peak * 0.95
    
    c_mono = np.corrcoef(mix, ref_mono)[0, 1]
    c_l = np.corrcoef(mix, ref_48k[:, 0])[0, 1]
    c_r = np.corrcoef(mix, ref_48k[:, 1])[0, 1]
    print(f"{name:40s} | {c_mono:12.4f} | {c_l:12.4f} | {c_r:12.4f}")

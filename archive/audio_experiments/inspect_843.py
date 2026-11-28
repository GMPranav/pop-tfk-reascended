import os, sys
import soundfile as sf
import numpy as np
import scipy.signal

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
print(f"Ref length: {len(ref_data)} samples at {ref_sr} Hz ({len(ref_data)/ref_sr:.3f}s)")
if ref_data.ndim == 2:
    print(f"Ref L max: {np.max(np.abs(ref_data[:, 0])):.3f}, R max: {np.max(np.abs(ref_data[:, 1])):.3f}")

# Let's inspect WAV_843 layers
layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    print(f"L{i}: length {len(d)} ({len(d)/sr:.2f}s), rms={np.sqrt(np.mean(d**2)):.4f}, max={np.max(np.abs(d)):.4f}")
    layers.append(d)

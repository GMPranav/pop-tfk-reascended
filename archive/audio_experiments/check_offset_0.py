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
    layers.append(d[:target_len])
layers = np.array(layers)

print("Correlation with first 16.77s (offset 0):")
for i in range(6):
    c = np.corrcoef(layers[i], ref_mono)[0, 1]
    print(f"  Layer {i+1} (offset 0): corr = {c:.4f}")

# Also check least squares weights at offset 0
w, _, _, _ = np.linalg.lstsq(layers.T, ref_mono, rcond=None)
pred = layers.T @ w
c = np.corrcoef(pred, ref_mono)[0, 1]
print(f"Offset 0 combined corr = {c:.4f}")
print("Offset 0 weights:", [f"L{i+1}: {weight:.4f}" for i, weight in enumerate(w)])

import os, sys
import soundfile as sf
import numpy as np
import scipy.signal

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
target_len = 804979
# Resample both L and R channels of ref
ref_L = scipy.signal.resample(ref_data[:, 0], target_len)
ref_R = scipy.signal.resample(ref_data[:, 1], target_len)

off = 1866317

layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    layers.append(d[off:off+target_len])
layers = np.array(layers) # (6, target_len)

# Solve for Left channel
w_L, _, _, _ = np.linalg.lstsq(layers.T, ref_L, rcond=None)
pred_L = layers.T @ w_L
corr_L = np.corrcoef(pred_L, ref_L)[0, 1]

# Solve for Right channel
w_R, _, _, _ = np.linalg.lstsq(layers.T, ref_R, rcond=None)
pred_R = layers.T @ w_R
corr_R = np.corrcoef(pred_R, ref_R)[0, 1]

print(f"Left channel fit: corr = {corr_L:.4f}")
print("Left weights:", [f"L{i+1}: {w:.4f}" for i, w in enumerate(w_L)])

print(f"\nRight channel fit: corr = {corr_R:.4f}")
print("Right weights:", [f"L{i+1}: {w:.4f}" for i, w in enumerate(w_R)])

# Let's inspect which layers have significant positive energy in L and R
print("\nLayer RMS in segment:")
for i in range(6):
    rms = np.sqrt(np.mean(layers[i]**2))
    print(f"Layer {i+1}: RMS={rms:.4f}, weight_L={w_L[i]:.4f}, weight_R={w_R[i]:.4f}")

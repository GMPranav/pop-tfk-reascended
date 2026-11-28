import os, sys
import soundfile as sf
import numpy as np
import scipy.signal

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
ref_mono = ref_data.mean(axis=1) if ref_data.ndim == 2 else ref_data

# Compute envelope of ref_mono
ref_env = np.abs(scipy.signal.hilbert(ref_mono))
# lowpass filter envelope at 20 Hz
b, a = scipy.signal.butter(2, 20.0 / (ref_sr / 2))
ref_env = scipy.signal.filtfilt(b, a, ref_env)
# Resample to 100 Hz
t_ref = np.arange(0, len(ref_mono)) / ref_sr
ref_env_100 = scipy.signal.resample(ref_env, int(round(len(ref_mono) * 100 / ref_sr)))

# Load layers and compute envelopes
layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    layers.append(d)
layers = np.array(layers)

# For each layer, compute envelope at 100 Hz
layers_env_100 = []
for i in range(6):
    env = np.abs(scipy.signal.hilbert(layers[i]))
    env = scipy.signal.filtfilt(b, a, env)
    env_100 = scipy.signal.resample(env, int(round(len(layers[i]) * 100 / sr)))
    layers_env_100.append(env_100)
layers_env_100 = np.array(layers_env_100)

print("Envelopes computed at 100 Hz. Now scanning cross-correlation of envelopes...")

# Cross-correlate envelope of ref with envelope of each layer and sum
for i in range(6):
    corr = scipy.signal.correlate(layers_env_100[i], ref_env_100, mode='valid')
    k = np.ones(len(ref_env_100))
    pwr = scipy.signal.correlate(layers_env_100[i]**2, k, mode='valid')
    norm = np.linalg.norm(ref_env_100) * np.sqrt(np.maximum(pwr, 1e-12))
    ncorr = corr / norm
    top = np.argsort(ncorr)[-3:][::-1]
    print(f"Layer {i+1} envelope matches:")
    for idx in top:
        print(f"  {idx/100:.2f}s (corr={ncorr[idx]:.4f})")

# Sum of all layer envelopes
sum_env = layers_env_100.sum(axis=0)
corr = scipy.signal.correlate(sum_env, ref_env_100, mode='valid')
k = np.ones(len(ref_env_100))
pwr = scipy.signal.correlate(sum_env**2, k, mode='valid')
norm = np.linalg.norm(ref_env_100) * np.sqrt(np.maximum(pwr, 1e-12))
ncorr = corr / norm
top = np.argsort(ncorr)[-5:][::-1]
print("Sum of envelopes matches:")
for idx in top:
    print(f"  {idx/100:.2f}s (corr={ncorr[idx]:.4f})")

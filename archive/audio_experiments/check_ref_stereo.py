import os, sys
import soundfile as sf
import numpy as np

ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'
data, sr = sf.read(ref_path)

print(f"Data shape: {data.shape}")
print(f"Left RMS: {np.sqrt(np.mean(data[:, 0]**2)):.4f}, Right RMS: {np.sqrt(np.mean(data[:, 1]**2)):.4f}")
print(f"L and R difference RMS: {np.sqrt(np.mean((data[:, 0] - data[:, 1])**2)):.4f}")
print(f"L and R correlation: {np.corrcoef(data[:, 0], data[:, 1])[0, 1]:.4f}")

import os, sys
import soundfile as sf
import numpy as np

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
# Let's inspect ref_data: what frequency bands have energy?
# FFT of ref_data
ref_mono = ref_data.mean(axis=1) if ref_data.ndim == 2 else ref_data
fft_ref = np.abs(np.fft.rfft(ref_mono))
freqs_ref = np.fft.rfftfreq(len(ref_mono), 1.0 / ref_sr)

print("Reference spectrum:")
bands = [(0, 200), (200, 500), (500, 1000), (1000, 2000), (2000, 4000), (4000, 5500)]
for low, high in bands:
    mask = (freqs_ref >= low) & (freqs_ref < high)
    pwr = np.sum(fft_ref[mask]**2)
    print(f"  {low:4d}-{high:4d} Hz: energy = {pwr:.2e}")

# Now let's inspect the layers at 38.88s (804979 samples at 48kHz)
off = 1866312
target_len = 804979

print("\nLayer spectra in segment 38.88s - 55.65s:")
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    seg = d[off:off+target_len]
    fft_seg = np.abs(np.fft.rfft(seg))
    freqs_seg = np.fft.rfftfreq(len(seg), 1.0 / sr)
    energies = []
    for low, high in bands:
        mask = (freqs_seg >= low) & (freqs_seg < high)
        pwr = np.sum(fft_seg[mask]**2)
        energies.append(f"{pwr:.1e}")
    print(f"Layer {i}: energies = {', '.join(energies)}")

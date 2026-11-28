import os, sys
import soundfile as sf
import numpy as np
import scipy.signal
import itertools

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
target_len = 804979
ref_48k = scipy.signal.resample(ref_data, target_len)
ref_mono = ref_48k.mean(axis=1) if ref_48k.ndim == 2 else ref_48k

off = 1866317

layers = []
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    layers.append(d[off:off+target_len])
layers = np.array(layers) # (6, target_len)

# Test all 63 subsets of layers
results = []
for k in range(1, 7):
    for combo in itertools.combinations(range(6), k):
        # Equal mix of selected layers
        mix = np.sum(layers[list(combo)], axis=0)
        c = np.corrcoef(mix, ref_mono)[0, 1]
        combo_name = "+".join([f"L{idx+1}" for idx in combo])
        results.append((c, combo_name, combo))

results.sort(key=lambda x: x[0], reverse=True)

print("Top 15 layer combinations (equal volume mix):")
for c, name, combo in results[:15]:
    print(f"  {name:25s}: corr = {c:.4f}")

# Also test with optimal scale per layer in the combo
print("\nTop 10 layer combinations with least-squares gain per layer:")
ls_results = []
for k in range(1, 7):
    for combo in itertools.combinations(range(6), k):
        sub = layers[list(combo)] # (k, target_len)
        w, _, _, _ = np.linalg.lstsq(sub.T, ref_mono, rcond=None)
        # only keep if weights are positive (natural audio mix)
        if all(weight > 0 for weight in w):
            pred = sub.T @ w
            c = np.corrcoef(pred, ref_mono)[0, 1]
            combo_name = "+".join([f"L{idx+1}" for idx in combo])
            ls_results.append((c, combo_name, combo, w))

ls_results.sort(key=lambda x: x[0], reverse=True)
for c, name, combo, w in ls_results[:10]:
    w_str = ", ".join([f"L{combo[i]+1}={w[i]:.2f}" for i in range(len(combo))])
    print(f"  {name:25s}: corr = {c:.4f} ({w_str})")

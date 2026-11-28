import os, sys
import soundfile as sf
import numpy as np
import librosa

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

ref_data, ref_sr = sf.read(ref_path)
ref_mono = ref_data.mean(axis=1) if ref_data.ndim == 2 else ref_data

# Resample ref to 22050 for librosa
ref_22k = librosa.resample(ref_mono, orig_sr=ref_sr, target_sr=22050)
chroma_ref = librosa.feature.chroma_cqt(y=ref_22k, sr=22050, hop_length=512)
# Normalize columns
chroma_ref /= (np.linalg.norm(chroma_ref, axis=0, keepdims=True) + 1e-6)
ref_frames = chroma_ref.shape[1]
print(f"Ref chroma frames: {ref_frames} ({ref_frames * 512 / 22050:.2f}s)")

# Load each layer, downsample to 22050, compute chroma
for i in range(1, 7):
    p = os.path.join(base_dir, f'WAV_843_L{i}.wav')
    d, sr = sf.read(p)
    d_22k = librosa.resample(d, orig_sr=sr, target_sr=22050)
    chroma_lay = librosa.feature.chroma_cqt(y=d_22k, sr=22050, hop_length=512)
    chroma_lay /= (np.linalg.norm(chroma_lay, axis=0, keepdims=True) + 1e-6)
    
    # Cross correlate chroma across time
    # For each frame shift t, compute dot product of chroma_ref and chroma_lay[:, t:t+ref_frames]
    scores = []
    for t in range(0, chroma_lay.shape[1] - ref_frames, 2):
        score = np.mean(np.sum(chroma_ref * chroma_lay[:, t:t+ref_frames], axis=0))
        scores.append((score, t))
    scores.sort(key=lambda x: x[0], reverse=True)
    best_score, best_t = scores[0]
    best_sec = best_t * 512 / 22050
    print(f"Layer {i}: best chroma match at {best_sec:6.2f}s (score={best_score:.4f})")
    for s, t in scores[:3]:
        print(f"    top: {t * 512 / 22050:6.2f}s (score={s:.4f})")

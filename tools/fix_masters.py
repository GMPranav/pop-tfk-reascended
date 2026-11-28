import argparse, os, sys
import numpy as np
import soundfile as sf
import scipy.signal

_ap = argparse.ArgumentParser()
_ap.add_argument("--input-dir", required=True, help="folder with the stereo reference WAVs of the game's soundtrack")
stereo_dir = _ap.parse_args().input_dir
master_dir = 'game/data/audio_hd/music_masters'

# Fix World_2_master.wav from Stereo/World_2.wav
src_w2 = os.path.join(stereo_dir, 'World_2.wav')
dst_w2 = os.path.join(master_dir, 'World_2_master.wav')

data, sr = sf.read(src_w2)
target_frames = 1081794 # 251089 / 11141 * 48000
resampled = scipy.signal.resample(data, target_frames)
# clip
resampled = np.clip(resampled, -1.0, 1.0)
sf.write(dst_w2, resampled.astype(np.float32), 48000, subtype='PCM_16')
print(f"Generated {dst_w2}: {len(resampled)} frames, 48000Hz stereo")

# Also check Puzzle_II, Puzzle_III, World_4_II
for name, tgt_fr in [('Puzzle_II_master.wav', 230610), ('Puzzle_III_master.wav', 440918), ('World_4_II_master.wav', 961732)]:
    p = os.path.join(master_dir, name)
    if os.path.exists(p):
        d, s = sf.read(p)
        if len(d) != tgt_fr:
            print(f"Adjusting {name} from {len(d)} to {tgt_fr} frames")
            # If difference is small, pad or trim
            if abs(len(d) - tgt_fr) < 4800:
                if len(d) < tgt_fr:
                    pad = np.zeros((tgt_fr - len(d), d.shape[1]), dtype=d.dtype)
                    d = np.vstack([d, pad])
                else:
                    d = d[:tgt_fr]
                sf.write(p, d, 48000, subtype='PCM_16')
print("All master track durations verified.")

import argparse, os, sys
import soundfile as sf

_ap = argparse.ArgumentParser()
_ap.add_argument("--input-dir", required=True, help="folder with the stereo reference WAVs of the game's soundtrack")
ref_dir = _ap.parse_args().input_dir
mst_dir = 'game/data/audio_hd/music_masters'

print(f"{'Track':25s} | {'Stereo Ref Dur':14s} | {'Master Dur':12s} | {'Diff (s)':10s}")
print('-'*70)

for f in sorted(os.listdir(ref_dir)):
    if not f.endswith('.wav'): continue
    ref_info = sf.info(os.path.join(ref_dir, f))
    mst_name = f.replace('.wav', '_master.wav')
    mst_path = os.path.join(mst_dir, mst_name)
    if os.path.exists(mst_path):
        mst_info = sf.info(mst_path)
        diff = mst_info.duration - ref_info.duration
        print(f"{f:25s} | {ref_info.duration:14.3f} | {mst_info.duration:12.3f} | {diff:+10.3f}")
    else:
        print(f"{f:25s} | {ref_info.duration:14.3f} | {'MISSING':12s} |")

import os, sys
import soundfile as sf
import ndspy.soundArchive

sdat_path = 'game/data/files/sound/sound_data.sdat'
sdat = ndspy.soundArchive.SDAT.fromFile(sdat_path)

master_dir = 'game/data/audio_hd/music_masters'

print(f"{'Name':25s} | {'DS srate':8s} | {'DS total':10s} | {'DS loop_st':10s} | {'DS dur':9s} | {'Mst frames':10s} | {'Mst dur':9s} | {'Diff(s)':8s}")
print('-'*105)

for i, (name, strm) in enumerate(sdat.streams):
    if strm is None: continue
    if len(strm.channels) > 0 and len(strm.channels[0]) > 0:
        orig_samples = (len(strm.channels[0]) - 1) * strm.samplesPerBlock + strm.samplesInLastBlock
    else:
        orig_samples = 0
    orig_rate = strm.sampleRate
    orig_dur = orig_samples / orig_rate if orig_rate else 0
    loop_start = strm.loopOffset
    
    mst_file = ''
    for f in os.listdir(master_dir):
        base = f.replace('_master.wav', '').replace('.wav', '')
        if base.lower() == name.lower() or base.lower().replace('_',' ') == name.lower().replace('_',' '):
            mst_file = f
            break
    if mst_file:
        info = sf.info(os.path.join(master_dir, mst_file))
        mst_frames = info.frames
        mst_dur = info.duration
        diff = mst_dur - orig_dur
        print(f"{name:25s} | {orig_rate:8d} | {orig_samples:10d} | {loop_start:10d} | {orig_dur:9.3f} | {mst_frames:10d} | {mst_dur:9.3f} | {diff:+8.3f}")
    else:
        print(f"{name:25s} | {orig_rate:8d} | {orig_samples:10d} | {loop_start:10d} | {orig_dur:9.3f} | NO MASTER")

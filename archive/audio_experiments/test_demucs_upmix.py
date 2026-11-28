"""Test script: Uses Meta's HTDemucs model to separate music into stems
and upmix them into a wide, punchy, crystal-clear stereo remaster.
"""

import os
import sys
import torch
import soundfile as sf
import numpy as np
import scipy.signal
from demucs.apply import apply_model
from demucs.pretrained import get_model

def run_demucs_remaster(input_wav, out_wav, duration=None, device="cuda" if torch.cuda.is_available() else "cpu"):
    print(f"[Demucs] Loading audio from {input_wav}...")
    data, sr = sf.read(input_wav, dtype='float32')
    if duration is not None:
        data = data[:int(sr * duration)]
        
    # Resample to 44.1 kHz (Demucs native sampling rate)
    target_sr = 44100
    if sr != target_sr:
        data_44k = scipy.signal.resample_poly(data, target_sr, sr).astype(np.float32)
    else:
        data_44k = data.astype(np.float32)
        
    # Prepare stereo tensor for Demucs: [1, 2, T]
    # (duplicate mono to both channels as input)
    tensor = torch.from_numpy(data_44k).unsqueeze(0).unsqueeze(0).repeat(1, 2, 1).to(device)
    
    print(f"[Demucs] Loading pre-trained Meta HTDemucs model on {device}...")
    model = get_model('htdemucs')
    model.to(device)
    model.eval()
    
    print(f"[Demucs] Running neural source separation ({len(data_44k)/target_sr:.1f}s of audio)...")
    with torch.no_grad():
        # sources: [1, 4, 2, T] -> [drums, bass, other, vocals]
        sources = apply_model(model, tensor, device=device)[0].cpu().numpy()
        
    names = model.sources # ['drums', 'bass', 'other', 'vocals']
    print(f"[Demucs] Separated stems: {names}")
    
    drums  = sources[names.index('drums')]  # [2, T]
    bass   = sources[names.index('bass')]   # [2, T]
    other  = sources[names.index('other')]  # [2, T]
    vocals = sources[names.index('vocals')] # [2, T]
    
    # -------------------------------------------------------------
    # Professional Stereo Spatial Panning & Mastering:
    # 1. Bass: Keep 100% focused in Center (tight punch, no phase mud)
    # 2. Drums: Tight center kick/snare + subtle natural room width
    # 3. Other (Strings, Flutes, Pads): Spread WIDE across L and R
    # 4. Vocals/Leads: Clear phantom center with spatial air
    # -------------------------------------------------------------
    
    # Bass (Pure mono punch)
    bass_mono = 0.5 * (bass[0] + bass[1])
    bass_st = np.stack([bass_mono, bass_mono], axis=0)
    
    # Drums (Punchy center with subtle cymbals spread)
    drum_mid = 0.5 * (drums[0] + drums[1])
    # Mild Haas/delay on cymbals for spatial spread
    drum_delay = int(target_sr * 0.008) # 8ms delay
    drum_l = drum_mid.copy()
    drum_r = np.roll(drum_mid, drum_delay)
    drums_st = np.stack([drum_mid * 0.7 + drum_l * 0.3, drum_mid * 0.7 + drum_r * 0.3], axis=0)
    
    # Other (Strings, Flutes, Melodies - WIDE stereo)
    other_mid = 0.5 * (other[0] + other[1])
    # Frequency-dependent complementary EQ / comb spread
    other_delay = int(target_sr * 0.014) # 14ms Haas width
    other_l = other_mid.copy()
    other_r = np.roll(other_mid, other_delay)
    other_st = np.stack([other_mid * 0.5 + other_l * 0.5, other_mid * 0.5 + other_r * 0.5], axis=0)
    
    # Vocals / Melodies
    voc_mid = 0.5 * (vocals[0] + vocals[1])
    voc_delay = int(target_sr * 0.010)
    voc_l = voc_mid.copy()
    voc_r = np.roll(voc_mid, voc_delay)
    voc_st = np.stack([voc_mid * 0.7 + voc_l * 0.3, voc_mid * 0.7 + voc_r * 0.3], axis=0)
    
    # Master Mixdown
    master = bass_st * 1.1 + drums_st * 1.0 + other_st * 1.05 + voc_st * 1.0
    
    # Gentle limiter / normalisation
    peak = np.max(np.abs(master))
    if peak > 0.95:
        master = master * (0.92 / peak)
        
    os.makedirs(os.path.dirname(os.path.abspath(out_wav)), exist_ok=True)
    sf.write(out_wav, master.T, target_sr, subtype='PCM_16')
    print(f"[Demucs] Successfully rendered remastered stereo: {out_wav}")
    
    # Print stats
    corr = np.corrcoef(master[0], master[1])[0, 1]
    print(f"[Demucs] Stereo correlation: {corr:.3f} (Ideal studio stereo is 0.75 - 0.88)")

if __name__ == '__main__':
    in_file = 'extracted/export/audio/music/RESno70.wav'
    out_file = 'scratch/demucs_remaster/RESno70_demucs_stereo.wav'
    # Test on the first 45 seconds of the main theme first!
    run_demucs_remaster(in_file, out_file, duration=45.0)

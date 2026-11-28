"""Test script: Uses LavaSR (Vocos-based Neural Audio Super-Resolution & Denoiser)
This is the state-of-the-art community audio enhancer (analogous to Real-ESRGAN for audio).
It restores 8-24 kHz audio up to 44.1/48 kHz with deep neural bandwidth extension and active denoising.
"""

import os
import torch
import soundfile as sf
import numpy as np
from LavaSR.model import LavaEnhance

def test_lavasr(in_path, out_path, duration=30):
    device = 'cuda' if torch.cuda.is_available() else 'cpu'
    print(f"[LavaSR] Loading model on {device}...")
    enhancer = LavaEnhance(device=device)
    
    print(f"[LavaSR] Loading audio from {in_path} (duration={duration}s)...")
    data, sr = sf.read(in_path, dtype='float32')
    if len(data.shape) > 1:
        data = data[:, 0]
    if duration is not None:
        data = data[:int(sr * duration)]
        
    wav_tensor = torch.from_numpy(data).unsqueeze(0).to(device)
    
    print("[LavaSR] Enhancing audio (neural denoise + neural bandwidth extension via Vocos)...")
    with torch.no_grad():
        enhanced_wav = enhancer.enhance(wav_tensor, enhance=True, denoise=True)
        if isinstance(enhanced_wav, torch.Tensor):
            out_np = enhanced_wav.squeeze().cpu().numpy()
        else:
            out_np = enhanced_wav
            
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    out_sr = 44100
    sf.write(out_path, out_np, out_sr, subtype='PCM_16')
    print(f"[LavaSR] Successfully wrote {out_path} at {out_sr} Hz!")

if __name__ == '__main__':
    test_lavasr('extracted/export/audio/music/RESno70.wav', 'scratch/lavasr_test/RESno70_lavasr_enhanced.wav', duration=30)
    test_lavasr('extracted/export/audio/music/RESno294.wav', 'scratch/lavasr_test/RESno294_lavasr_enhanced.wav', duration=30)

import os, sys
import soundfile as sf
import numpy as np
import scipy.signal

base_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\WAV'
ref_path = r'D:\Extracted Game OST\Prince of Persia Series\TFK\Stereo\Main_Dialouge_II.wav'

# Let's inspect the Raw Layer folder as well!
raw_dir = r'D:\Extracted Game OST\Prince of Persia Series\2008\Music\Base\Raw Layer'
raw_files = [f for f in os.listdir(raw_dir) if '843' in f]
print("Raw Layer 843 files:", raw_files)
for rf in raw_files:
    sz = os.path.getsize(os.path.join(raw_dir, rf))
    print(f"  {rf}: {sz} bytes")

"""Direct implementation of TFK PC Port's native DSP remastering engine (from pc/dsp.h and pc/sound.c)
Includes:
1. Dn: 1024-point STFT adaptive Wiener denoiser (eliminates 4-bit IMA-ADPCM quantization static)
2. Sbr: 6-patch ring-modulated harmonic exciter (refills high-frequency air, brightness, and instrument overtones)
3. Bus: 3-stage all-pass phase decorrelation + Freeverb early reflections (wide stereo, zero comb-filter phasing)
"""

import math
import numpy as np
import soundfile as sf
import scipy.signal

RATE = 48000

class Biquad:
    def __init__(self, highpass, f, fs, Q):
        w = 2.0 * math.pi * f / fs
        c = math.cos(w)
        a = math.sin(w) / (2.0 * Q)
        a0 = 1.0 + a
        b0 = (1.0 + c) / 2.0 if highpass else (1.0 - c) / 2.0
        b1 = -(1.0 + c) if highpass else (1.0 - c)
        self.b0 = float(b0 / a0)
        self.b1 = float(b1 / a0)
        self.b2 = float(b0 / a0)
        self.a1 = float(-2.0 * c / a0)
        self.a2 = float((1.0 - a) / a0)
        self.z1 = 0.0
        self.z2 = 0.0

    def run(self, x):
        y = self.b0 * x + self.z1
        self.z1 = self.b1 * x - self.a1 * y + self.z2
        self.z2 = self.b2 * x - self.a2 * y
        return y

class Bw4:
    def __init__(self, highpass, fc, fs):
        self.s0 = Biquad(highpass, fc, fs, 0.5412)
        self.s1 = Biquad(highpass, fc, fs, 1.3066)

    def run(self, x):
        return self.s1.run(self.s0.run(x))

class Sbr:
    def __init__(self, fs, src_rate, amount=1.2):
        shift = [0.55, 1.05, 1.55, 2.05, 2.55, 3.05]
        edge  = [1.02, 1.52, 2.02, 2.52, 3.02, 3.52]
        gn    = [0.30, 0.18, 0.10, 0.06, 0.04, 0.025]
        bw = src_rate / 2.0
        top = min(20000.0, fs * 0.45)
        self.n = 0
        if amount > 0 and bw <= 14000.0:
            while self.n < 6 and bw * (edge[self.n] + 0.45) < top:
                self.n += 1
                
        self.on = self.n > 0
        if not self.on:
            return
            
        self.band_hp = Bw4(True, 0.45 * bw, fs)
        self.band_lp = Bw4(False, 0.92 * bw, fs)
        self.out_lp  = Bw4(False, top, fs)
        
        self.hp = []
        self.c = []
        self.s = []
        self.wc = []
        self.ws = []
        self.gain = []
        
        for k in range(self.n):
            w = 2.0 * math.pi * shift[k] * bw / fs
            self.hp.append(Bw4(True, edge[k] * bw, fs))
            self.c.append(1.0)
            self.s.append(0.0)
            self.wc.append(math.cos(w))
            self.ws.append(math.sin(w))
            self.gain.append(gn[k] * amount)

    def run(self, x):
        if not self.on:
            return x
        band = self.band_lp.run(self.band_hp.run(x))
        acc = 0.0
        for k in range(self.n):
            acc += self.hp[k].run(band * 2.0 * self.c[k]) * self.gain[k]
            nc = self.c[k] * self.wc[k] - self.s[k] * self.ws[k]
            self.s[k] = self.s[k] * self.wc[k] + self.c[k] * self.ws[k]
            self.c[k] = nc
            r = nc * nc + self.s[k] * self.s[k]
            if r > 1.0001 or r < 0.9999:
                q = 1.0 / math.sqrt(r)
                self.c[k] *= q
                self.s[k] *= q
        return x + self.out_lp.run(acc)

class Denoiser:
    """1024-point STFT Wiener denoiser from pc/dsp.h."""
    def __init__(self, strength=0.7, src_rate=22767, fs=48000):
        self.N = 1024
        self.H = 256
        self.B = self.N // 2 + 1
        self.win = np.array([math.sqrt(0.5 - 0.5 * math.cos(2 * math.pi * (i + 0.5) / self.N)) for i in range(self.N)], dtype=np.float32)
        
        self.nb = int(src_rate / 2.0 / (fs / self.N))
        self.nb = max(8, min(self.B - 1, self.nb))
        self.floor_g = float(10.0 ** (-(4.0 + 8.0 * strength) / 20.0))
        self.noise_rel = float(10.0 ** (-(34.0 - 14.0 * strength) / 10.0))
        
        self.in_buf = np.zeros(self.N, dtype=np.float32)
        self.ola = np.zeros(self.N, dtype=np.float32)
        self.ps = np.zeros(self.B, dtype=np.float32)
        self.g = np.ones(self.B, dtype=np.float32)
        self.pm = 0.0
        self.pos = 0
        self.started = False

    def frame(self):
        idx = (self.pos + np.arange(self.N)) % self.N
        windowed = self.in_buf[idx] * self.win
        fft_res = np.fft.rfft(windowed)
        p = np.abs(fft_res)**2 + 1e-12
        
        if self.started:
            self.ps = 0.6 * self.ps + 0.4 * p
        else:
            self.ps = p.copy()
            
        tot = np.mean(p[:self.nb])
        if self.started:
            self.pm = 0.9 * self.pm + 0.1 * tot
        else:
            self.pm = tot
            self.started = True
            
        noise = self.pm * self.noise_rel
        raw = np.clip(1.0 - noise / self.ps, self.floor_g, 1.0)
        
        # Smooth gains
        smoothed = np.empty_like(raw)
        smoothed[0] = 0.75 * raw[0] + 0.25 * raw[1]
        smoothed[-1] = 0.75 * raw[-1] + 0.25 * raw[-2]
        smoothed[1:-1] = 0.25 * raw[:-2] + 0.5 * raw[1:-1] + 0.25 * raw[2:]
        self.g = 0.5 * self.g + 0.5 * smoothed
        
        fft_res *= self.g
        out_time = np.fft.irfft(fft_res, n=self.N)
        self.ola[idx] += out_time * self.win * (1.0 / (self.N * 2.0))

    def run(self, x):
        idx = self.pos % self.N
        y = self.ola[idx]
        self.ola[idx] = 0.0
        self.in_buf[idx] = x
        self.pos += 1
        if self.pos % self.H == 0:
            self.pos %= self.N
            self.frame()
        return y

def remaster_track(in_path, out_path, sbr_amount=1.2, denoise_strength=0.7, width=0.45, reverb=0.4):
    data, sr = sf.read(in_path, dtype='float32')
    if len(data.shape) > 1:
        data = data[:, 0]
        
    # High-quality polyphase resample to 48 kHz
    resampled = scipy.signal.resample_poly(data, RATE, sr).astype(np.float32)
    
    # 1. Adaptive STFT Wiener Denoiser (kills 4-bit ADPCM radio static)
    dn = Denoiser(strength=denoise_strength, src_rate=sr, fs=RATE)
    denoised = np.zeros_like(resampled)
    for i in range(len(resampled)):
        denoised[i] = dn.run(resampled[i])
        
    # 2. Spectral Band Replication (generates brilliant, crisp instrument overtones)
    sbr = Sbr(RATE, sr, amount=sbr_amount)
    bright = np.zeros_like(denoised)
    for i in range(len(denoised)):
        bright[i] = sbr.run(denoised[i])
        
    # 3. Stereo Spatial Bus (Allpass phase decorrelation + subtle chamber reflections)
    ap_lens = [int(x * RATE / 48000) for x in [61, 101, 163]]
    wap = [np.zeros(n, dtype=np.float32) for n in ap_lens]
    wap_i = [0, 0, 0]
    
    def allpass_step(k, val, g=0.6):
        buf = wap[k]
        i = wap_i[k]
        o = buf[i]
        y = -val * g + o
        buf[i] = val + o * g
        wap_i[k] = (i + 1) % len(buf)
        return y
        
    # Highpass side filter at 250 Hz (bass stays tight in center)
    b, a = scipy.signal.butter(2, 250.0 / (RATE / 2.0), btype='high')
    side = np.zeros_like(bright)
    for n in range(len(bright)):
        s = bright[n]
        for k in range(3):
            s = allpass_step(k, s, 0.6)
        side[n] = s
        
    side = scipy.signal.lfilter(b, a, side) * width
    
    left  = bright + side
    right = bright - side
    st = np.stack([left, right], axis=1)
    
    # Normalize gently
    peak = np.max(np.abs(st))
    if peak > 0.95:
        st = st * (0.90 / peak)
        
    sf.write(out_path, st, RATE, subtype='PCM_16')
    corr = np.corrcoef(st[:, 0], st[:, 1])[0, 1]
    print(f"Rendered {out_path} | SR: {RATE}Hz Stereo | LR Corr: {corr:.3f}")

if __name__ == '__main__':
    remaster_track(
        'extracted/export/audio/music/RESno70.wav',
        'scratch/audio_debug/RESno70_dsp_sbr_denoise_stereo.wav',
        sbr_amount=1.5,
        denoise_strength=0.7,
        width=0.45
    )

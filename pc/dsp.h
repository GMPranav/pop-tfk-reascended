/* Small DSP kit shared by the audio remaster step (remaster.c, offline, per sample wave) and the sound engine (sound.c, real time, for the
   streamed music): Butterworth biquads, the "band replication" bandwidth extender, and the CRC that identifies a wave. Header-only. */
#ifndef PC_DSP_H
#define PC_DSP_H
#include <math.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    float b0, b1, b2, a1, a2, z1, z2;
} Bq;

static inline void bq_design(Bq *q, int highpass, double f, double fs, double Q) {
    double w = 2.0 * 3.14159265358979 * f / fs, c = cos(w), a = sin(w) / (2.0 * Q), a0 = 1.0 + a;
    double b0 = highpass ? (1.0 + c) / 2 : (1.0 - c) / 2, b1 = highpass ? -(1.0 + c) : 1.0 - c;
    q->b0 = (float)(b0 / a0);
    q->b1 = (float)(b1 / a0);
    q->b2 = (float)(b0 / a0);
    q->a1 = (float)(-2.0 * c / a0);
    q->a2 = (float)((1.0 - a) / a0);
    q->z1 = q->z2 = 0;
}
static inline float bq_run(Bq *q, float x) {
    float y = q->b0 * x + q->z1;
    q->z1 = q->b1 * x - q->a1 * y + q->z2;
    q->z2 = q->b2 * x - q->a2 * y;
    return y;
}

/* 4th order Butterworth = two sections */
typedef struct {
    Bq s[2];
} Bw4;
static inline void bw4_design(Bw4 *f, int highpass, double fc, double fs) {
    bq_design(&f->s[0], highpass, fc, fs, 0.5412);
    bq_design(&f->s[1], highpass, fc, fs, 1.3066);
}
static inline float bw4_run(Bw4 *f, float x) {
    return bq_run(&f->s[1], bq_run(&f->s[0], x));
}

/* Band replication (SBR style): the sample material of a low-rate wave stops at its Nyquist frequency `bw`. The upper part of the
   spectrum (0.45 bw .. 0.92 bw) is shifted up by ring modulation, keeping one sideband, into consecutive slices above bw; every slice is
   weaker than the one below it, like the roll-off of real instruments. That refills the "air" the DS encoder threw away. It is linear
   (no intermodulation), so it follows the signal level by itself. */
#define SBR_PATCHES 6
typedef struct {
    int on, n;
    Bw4 band_hp, band_lp, hp[SBR_PATCHES], out_lp;
    double c[SBR_PATCHES], s[SBR_PATCHES], wc[SBR_PATCHES], ws[SBR_PATCHES]; /* rotating oscillators (state and per-sample rotation) */
    float gain[SBR_PATCHES];
} Sbr;

static inline void sbr_init(Sbr *s, double fs, double src_rate, double amount) {
    static const double shift[SBR_PATCHES] = {0.55, 1.05, 1.55, 2.05, 2.55, 3.05}, edge[SBR_PATCHES] = {1.02, 1.52, 2.02, 2.52, 3.02, 3.52},
                        gn[SBR_PATCHES] = {0.30, 0.18, 0.10, 0.06, 0.04, 0.025};
    double bw = src_rate / 2.0, top = 20000.0 < fs * 0.45 ? 20000.0 : fs * 0.45;
    s->on = 0;
    s->n = 0;
    if (amount <= 0 || bw > 14000.0)
        return;
    while (s->n < SBR_PATCHES && bw * (edge[s->n] + 0.45) < top)
        s->n++;
    if (!s->n)
        return;
    s->on = 1;
    bw4_design(&s->band_hp, 1, 0.45 * bw, fs);
    bw4_design(&s->band_lp, 0, 0.92 * bw, fs);
    bw4_design(&s->out_lp, 0, top, fs);
    for (int k = 0; k < s->n; k++) {
        double w = 2.0 * 3.14159265358979 * shift[k] * bw / fs;
        bw4_design(&s->hp[k], 1, edge[k] * bw, fs);
        s->c[k] = 1;
        s->s[k] = 0;
        s->wc[k] = cos(w);
        s->ws[k] = sin(w);
        s->gain[k] = (float)(gn[k] * amount);
    }
}
static inline float sbr_run(Sbr *s, float x) {
    if (!s->on)
        return x;
    float band = bw4_run(&s->band_lp, bw4_run(&s->band_hp, x)), acc = 0;
    for (int k = 0; k < s->n; k++) {
        acc += bw4_run(&s->hp[k], band * 2.0f * (float)s->c[k]) * s->gain[k];
        double nc = s->c[k] * s->wc[k] - s->s[k] * s->ws[k];
        s->s[k] = s->s[k] * s->wc[k] + s->c[k] * s->ws[k];
        s->c[k] = nc;
        double r = nc * nc + s->s[k] * s->s[k];
        if (r > 1.0001 || r < 0.9999) {
            double q = 1.0 / sqrt(r);
            s->c[k] *= q;
            s->s[k] *= q;
        }
    }
    return x + bw4_run(&s->out_lp, acc);
}

/* Noise reduction for the streamed music (4-bit ADPCM leaves broadband quantisation noise). The noise of an ADPCM stream scales with the
   signal (the step size adapts), so it is modelled as white noise a fixed number of dB below the current mean power of the band the
   stream actually contains (0 .. its Nyquist frequency): STFT with 1024 point sqrt-Hann windows at 75 % overlap, Wiener-style gain per bin
   against that level, floor limited, gains smoothed over frequency and time. Sustained notes are far above the model and pass untouched
   (a minimum-statistics floor tracker mistook them for noise and muffled sparse music). Latency: DN_N samples. */
#define DN_N 1024
#define DN_H 256
#define DN_B (DN_N / 2 + 1)
typedef struct {
    float in[DN_N], ola[DN_N], win[DN_N], ps[DN_B], nz[DN_B], g[DN_B], re[DN_N], im[DN_N];
    int pos, started, nb;
    float floor_g, noise_rel, pm;
} Dn;

static inline void dn_fft(float *re, float *im, int inverse) {
    static float cs[DN_N / 2], sn[DN_N / 2];
    static int init;
    if (!init) {
        for (int k = 0; k < DN_N / 2; k++) {
            cs[k] = (float)cos(2 * 3.14159265358979 * k / DN_N);
            sn[k] = (float)sin(2 * 3.14159265358979 * k / DN_N);
        }
        init = 1;
    }
    for (int i = 1, j = 0; i < DN_N; i++) {
        int bit = DN_N >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i];
            re[i] = re[j];
            re[j] = t;
            t = im[i];
            im[i] = im[j];
            im[j] = t;
        }
    }
    for (int len = 2; len <= DN_N; len <<= 1) {
        int half = len >> 1, step = DN_N / len;
        for (int i = 0; i < DN_N; i += len)
            for (int k = 0; k < half; k++) {
                float wr = cs[k * step], wi = inverse ? sn[k * step] : -sn[k * step];
                float xr = re[i + k + half] * wr - im[i + k + half] * wi, xi = re[i + k + half] * wi + im[i + k + half] * wr;
                re[i + k + half] = re[i + k] - xr;
                im[i + k + half] = im[i + k] - xi;
                re[i + k] += xr;
                im[i + k] += xi;
            }
    }
}
static inline void dn_init(Dn *d, double strength, double src_rate, double fs) {
    memset(d, 0, sizeof *d);
    for (int i = 0; i < DN_N; i++)
        d->win[i] = (float)sqrt(0.5 - 0.5 * cos(2 * 3.14159265358979 * (i + 0.5) / DN_N));
    d->nb = (int)(src_rate / 2.0 / (fs / DN_N));
    if (d->nb < 8)
        d->nb = 8;
    if (d->nb > DN_B - 1)
        d->nb = DN_B - 1;
    d->floor_g = (float)pow(10.0, -(4.0 + 8.0 * strength) / 20.0);     /* at most -9.6 dB at the default strength */
    d->noise_rel = (float)pow(10.0, -(34.0 - 14.0 * strength) / 10.0); /* assumed noise power relative to the mean bin power */
    for (int k = 0; k < DN_B; k++)
        d->g[k] = 1;
}
static inline void dn_frame(Dn *d) {
    for (int i = 0; i < DN_N; i++) {
        d->re[i] = d->in[(d->pos + i) % DN_N] * d->win[i];
        d->im[i] = 0;
    }
    dn_fft(d->re, d->im, 0);
    float tot = 0;
    for (int k = 0; k < DN_B; k++) {
        float p = d->re[k] * d->re[k] + d->im[k] * d->im[k] + 1e-12f;
        d->ps[k] = d->started ? 0.6f * d->ps[k] + 0.4f * p : p;
        if (k < d->nb)
            tot += p;
    }
    tot /= d->nb;
    d->pm = d->started ? 0.9f * d->pm + 0.1f * tot : tot;
    d->started = 1;
    float noise = d->pm * d->noise_rel, raw[DN_B];
    for (int k = 0; k < DN_B; k++) {
        float g = 1.0f - noise / d->ps[k];
        raw[k] = g < d->floor_g ? d->floor_g : g > 1 ? 1 : g;
    }
    for (int k = 0; k < DN_B; k++) {
        float f = 0.25f * raw[k > 0 ? k - 1 : 0] + 0.5f * raw[k] + 0.25f * raw[k < DN_B - 1 ? k + 1 : k];
        d->g[k] = 0.5f * d->g[k] + 0.5f * f;
        d->re[k] *= d->g[k];
        d->im[k] *= d->g[k];
        if (k > 0 && k < DN_N / 2) {
            d->re[DN_N - k] = d->re[k];
            d->im[DN_N - k] = -d->im[k];
        }
    }
    dn_fft(d->re, d->im, 1);
    for (int i = 0; i < DN_N; i++)
        d->ola[(d->pos + i) % DN_N] += d->re[i] * d->win[i] * (1.0f / (DN_N * 2.0f));
}
static inline float dn_run(Dn *d, float x) {
    int idx = d->pos % DN_N;
    float y = d->ola[idx];
    d->ola[idx] = 0;
    d->in[idx] = x;
    d->pos++;
    if (d->pos % DN_H == 0) {
        d->pos %= DN_N;
        dn_frame(d);
    }
    return y;
}

/* CRC32 of a wave (12 byte SWAV header + data): the key that links a wave in the game's memory to its remastered version */
static inline uint32_t dsp_crc_byte(uint32_t crc, uint8_t b) {
    static uint32_t tab[256];
    static int init;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            tab[i] = c;
        }
        init = 1;
    }
    return tab[(crc ^ b) & 255] ^ (crc >> 8);
}
#endif

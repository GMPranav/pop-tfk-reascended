/* Audio remaster step. Reads the extracted sound_data.sdat, decodes every wave of every wave archive exactly like the DS hardware does
   (IMA-ADPCM / PCM8 / PCM16), then rebuilds it at a higher sample rate:
     1. polyphase windowed-sinc upsampling (x4 for the 8-22 kHz material, x2 above), which removes the imaging a nearest-neighbour
        resampler adds when the wave is played back at pitch,
     2. band replication (dsp.h) that refills the octave above the wave's old Nyquist frequency,
   keeping the loop points exact (looped waves are processed as an unrolled loop so the filters are in their steady state at the wrap).
   Result: <game>/data/audio_hd/waves.hd, which sound.c looks up by the CRC of the wave. The extracted originals are never modified. */
#include "remaster.h"
#include "pc_util.h"
#include "dsp.h"
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int idx_tab[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
static const int step_tab[89] = {7,    8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,   28,
                                 31,   34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,  118,
                                 130,  143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,  494,
                                 544,  598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878, 2066,
                                 2272, 2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845, 8630,
                                 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

typedef struct {
    uint32_t crc, off, len, up;
} Ent;

typedef struct {
    float *x;
    int total, loop_start, loop_len, loop, rate;
} Wave;

/* decodes the wave at w (SWAV header) into floats; 0 on malformed data */
static int decode_wave(const uint8_t *w, size_t avail, Wave *o) {
    if (avail < 12)
        return 0;
    int fmt = w[0];
    o->loop = w[1] != 0;
    o->rate = (int)pc_le16(w + 2);
    uint32_t ls = pc_le16(w + 6), ll = pc_le32(w + 8);
    size_t nbytes = ((size_t)ls + ll) * 4;
    if (fmt > 2 || 12 + nbytes > avail || o->rate < 1000 || nbytes == 0)
        return 0;
    const uint8_t *d = w + 12;
    if (fmt == 0) {
        o->loop_start = (int)ls * 4;
        o->loop_len = (int)ll * 4;
    } else if (fmt == 1) {
        o->loop_start = (int)ls * 2;
        o->loop_len = (int)ll * 2;
    } else {
        o->loop_start = ((int)ls - 1) * 8;
        if (o->loop_start < 0)
            o->loop_start = 0;
        o->loop_len = (int)ll * 8;
    }
    o->total = o->loop_start + o->loop_len;
    if (o->total <= 0 || o->total > 40000000)
        return 0;
    o->x = (float *)malloc((size_t)o->total * sizeof(float));
    if (!o->x)
        return 0;
    if (fmt == 0)
        for (int i = 0; i < o->total; i++)
            o->x[i] = (int8_t)d[i] / 128.0f;
    else if (fmt == 1)
        for (int i = 0; i < o->total; i++)
            o->x[i] = (int16_t)pc_le16(d + i * 2) / 32768.0f;
    else {
        int pred = (int16_t)pc_le16(d), index = (int)(pc_le16(d + 2) & 127);
        if (index > 88)
            index = 88;
        for (int i = 0; i < o->total; i++) {
            uint32_t b = d[4 + (i >> 1)];
            int n = (i & 1) ? b >> 4 : b & 15;
            int step = step_tab[index], diff = step >> 3;
            if (n & 1)
                diff += step >> 2;
            if (n & 2)
                diff += step >> 1;
            if (n & 4)
                diff += step;
            pred += (n & 8) ? -diff : diff;
            if (pred > 32767)
                pred = 32767;
            if (pred < -32768)
                pred = -32768;
            index += idx_tab[n & 7];
            if (index < 0)
                index = 0;
            if (index > 88)
                index = 88;
            o->x[i] = pred / 32768.0f;
        }
    }
    return 1;
}

#define KHALF 16
static float sample_ext(const Wave *w, long i) { /* the wave extended by its loop, zero outside otherwise */
    if (i < 0)
        return 0;
    if (i >= w->total) {
        if (!w->loop || w->loop_len <= 0)
            return 0;
        i = w->loop_start + (i - w->loop_start) % w->loop_len;
    }
    return w->x[i];
}

/* windowed-sinc upsampling by `up` (cutoff just below the old Nyquist) */
static float *upsample(const Wave *w, int up) {
    static float tab[8][2 * KHALF];
    double c = 0.97, beta = 9.0, i0b = pc_bessel_i0(beta);
    for (int p = 0; p < up; p++) {
        double sum = 0;
        for (int k = -KHALF + 1; k <= KHALF; k++) {
            double t = k - (double)p / up, a = t * c * 3.14159265358979, sinc = fabs(a) < 1e-9 ? 1.0 : sin(a) / a, u = t / KHALF;
            double win = fabs(u) >= 1 ? 0 : pc_bessel_i0(beta * sqrt(1 - u * u)) / i0b;
            tab[p][k + KHALF - 1] = (float)(c * sinc * win);
            sum += tab[p][k + KHALF - 1];
        }
        for (int k = 0; k < 2 * KHALF; k++)
            tab[p][k] = (float)(tab[p][k] / sum);
    }
    long n_out = (long)w->total * up;
    float *y = (float *)malloc((size_t)n_out * sizeof(float));
    if (!y)
        return 0;
    for (int n = 0; n < w->total; n++) {
        float win[2 * KHALF];
        for (int k = 0; k < 2 * KHALF; k++)
            win[k] = sample_ext(w, (long)n + k - KHALF + 1);
        for (int p = 0; p < up; p++) {
            float a = 0;
            for (int k = 0; k < 2 * KHALF; k++)
                a += win[k] * tab[p][k];
            y[(long)n * up + p] = a;
        }
    }
    return y;
}

static void apply_sbr(float *y, long n, long ls, long ll, int loop, double fs, double rate) {
    Sbr s;
    sbr_init(&s, fs, rate, 1.0);
    if (!s.on)
        return;
    if (!loop || ll <= 0) {
        for (long i = 0; i < n; i++)
            y[i] = sbr_run(&s, y[i]);
        return;
    }
    long m = n + 2 * ll;
    float *b = (float *)malloc((size_t)m * sizeof(float));
    if (!b)
        return;
    for (long i = 0; i < n; i++)
        b[i] = y[i];
    for (long i = n; i < m; i++)
        b[i] = y[ls + (i - ls) % ll];
    for (long i = 0; i < m; i++)
        b[i] = sbr_run(&s, b[i]);
    long xf = ll / 2 < 400 ? ll / 2 : 400;
    for (long i = 0; i < n; i++) {
        if (i < ls) {
            y[i] = b[i];
            continue;
        }
        float wgt = xf > 0 && i - ls < xf ? (float)(i - ls) / xf : 1.0f;
        y[i] = b[i] * (1 - wgt) + b[i + ll] * wgt;
    }
    free(b);
}

int pc_remaster_audio(const char *game_dir, void (*progress)(int, int), char *err, size_t errsz) {
    char path[1100];
    uint8_t *d = 0;
    size_t dn = 0;
#define FAIL(...)                                                                                                                          \
    do {                                                                                                                                   \
        free(d);                                                                                                                           \
        PC_FAIL(__VA_ARGS__);                                                                                                              \
    } while (0)
    snprintf(path, sizeof path, "%s/data/files/sound/sound_data.sdat", game_dir);
    if (!(d = pc_slurp(path, &dn)))
        FAIL("cannot read %s (extract the game assets first)", path);
    if (dn < 0x40 || memcmp(d, "SDAT", 4))
        FAIL("sound_data.sdat is not an SDAT archive");
    uint32_t io = pc_le32(d + 0x18), fo = pc_le32(d + 0x20);
    if (io + 0x30 > dn || fo + 12 > dn)
        FAIL("sound_data.sdat: bad header");
    uint32_t wa_list = io + pc_le32(d + io + 8 + 3 * 4), n_wa = pc_le32(d + wa_list);
    uint32_t n_fat = pc_le32(d + fo + 8);
    /* pass 1: collect the waves */
    int cap = 1024, nw = 0;
    const uint8_t **wp = (const uint8_t **)malloc(cap * sizeof *wp);
    size_t *wl = (size_t *)malloc(cap * sizeof *wl);
    for (uint32_t i = 0; i < n_wa; i++) {
        uint32_t ro = pc_le32(d + wa_list + 4 + i * 4);
        if (!ro)
            continue;
        uint32_t fid = pc_le16(d + io + ro);
        if (fid >= n_fat)
            continue;
        uint32_t off = pc_le32(d + fo + 12 + fid * 16), sz = pc_le32(d + fo + 12 + fid * 16 + 4);
        if ((size_t)off + sz > dn || sz < 0x40)
            continue;
        uint32_t cnt = pc_le32(d + off + 0x38);
        for (uint32_t k = 0; k < cnt && 0x3c + (k + 1) * 4 <= sz; k++) {
            uint32_t wo = pc_le32(d + off + 0x3c + k * 4);
            if (wo + 12 > sz)
                continue;
            if (nw == cap) {
                cap *= 2;
                wp = (const uint8_t **)realloc(wp, cap * sizeof *wp);
                wl = (size_t *)realloc(wl, cap * sizeof *wl);
            }
            wp[nw] = d + off + wo;
            wl[nw] = sz - wo;
            nw++;
        }
    }
    Ent *ents = (Ent *)calloc(nw ? nw : 1, sizeof *ents);
    int ne = 0;
    size_t scap = 1 << 22, sn = 0;
    int16_t *samples = (int16_t *)malloc(scap * 2);
    for (int i = 0; i < nw; i++) {
        Wave w;
        memset(&w, 0, sizeof w);
        if (decode_wave(wp[i], wl[i], &w)) {
            uint32_t nbytes = (pc_le16(wp[i] + 6) + pc_le32(wp[i] + 8)) * 4, crc = 0xffffffffu;
            for (uint32_t k = 0; k < 12 + nbytes; k++)
                crc = dsp_crc_byte(crc, wp[i][k]);
            crc = ~crc;
            int dup = 0;
            for (int e = 0; e < ne; e++)
                if (ents[e].crc == crc) {
                    dup = 1;
                    break;
                }
            if (!dup) {
                int up = w.rate < 24000 ? 4 : w.rate < 48000 ? 2 : 1;
                long n = (long)w.total * up;
                float *y = upsample(&w, up);
                if (y) {
                    apply_sbr(y, n, (long)w.loop_start * up, (long)w.loop_len * up, w.loop, (double)w.rate * up, w.rate);
                    if (sn + n > scap) {
                        while (sn + n > scap)
                            scap *= 2;
                        samples = (int16_t *)realloc(samples, scap * 2);
                    }
                    for (long k = 0; k < n; k++) {
                        float v = y[k] * 32768.0f;
                        samples[sn + k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : (v < 0 ? v - 0.5f : v + 0.5f));
                    }
                    ents[ne].crc = crc;
                    ents[ne].off = (uint32_t)sn;
                    ents[ne].len = (uint32_t)n;
                    ents[ne].up = (uint32_t)up;
                    ne++;
                    sn += n;
                    free(y);
                }
            }
            free(w.x);
        }
        if (progress)
            progress(i + 1, nw);
    }
    snprintf(path, sizeof path, "%s/data/audio_hd", game_dir);
    _mkdir(path);
    snprintf(path, sizeof path, "%s/data/audio_hd/waves.hd", game_dir);
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(ents);
        free(samples);
        FAIL("cannot write %s", path);
    }
    uint32_t hdr[4] = {HD_MAGIC, 1, (uint32_t)ne, (uint32_t)sn};
    fwrite(hdr, 4, 4, f);
    fwrite(ents, sizeof(Ent), ne, f);
    fwrite(samples, 2, sn, f);
    fclose(f);
    free(ents);
    free(samples);
    free(wp);
    free(wl);
    free(d);
    return 0;
}

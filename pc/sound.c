/* The virtual ARM7's sound engine: what the Nitro SDK sound driver (snd_*.c on the ARM7) does on real hardware.
   The ARM9 sound library queues SNDCommand nodes; arm7.c hands every command here. Sequence data (SSEQ/SSAR MML), banks (SBNK) and
   wave archives (SWAR) are plain memory blobs inside main RAM, so the driver reads them straight from guest memory.
   Driver model: a 192 Hz tick (like the SDK's timer) runs the sequence players (tempo 240 = one sequence tick per driver tick),
   updates envelopes/LFOs, and the mixer renders 16 hardware channels (PCM8 / PCM16 / IMA-ADPCM / PSG square / noise) at 32768 Hz.
   With an audio device open the SDL callback pulls samples (and thereby drives the engine in real time); without one the engine is
   advanced from the frame tick so the game still sees players finishing (SND_GetPlayerStatus), just without producing sound.
   Approximations: envelope curves (attack/decay/sustain/release conversions), volume curves (square law), pan law, LFO scaling,
   nearest-neighbour resampling, and no capture / surround. */
#include "pc.h"
#include "pc_util.h"
#include "dsp.h"
#include "remaster.h"
#include <math.h>
#include <windows.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static int RATE = 32768; /* mix rate: 32768 Hz like the DS mixer, 48000 Hz in remaster mode */
#define NCH 16
#define NPLAYER 16
#define NTRACK 16
#define SILENT (-92544)
#define SAMPLES_PER_TICK (RATE / 192.0)

enum { T_PCM, T_PSG, T_NOISE };
enum { E_ATTACK, E_DECAY, E_SUSTAIN, E_RELEASE };

typedef struct {
    int active, type, env, locked, prio, owner_player, owner_track;
    int ampl, sustain_level, attack_rate, decay_rate, release_rate;
    int key, orig_key, velocity, len; /* len: remaining sequence ticks, -1 = held */
    float gain_track;                 /* track-derived gain (recomputed each tick) */
    int pan, tie;
    /* waveform */
    int format;    /* 0 pcm8 1 pcm16 2 adpcm */
    uint32_t data; /* guest address of the first sample byte (after any ADPCM header) */
    int loop;
    int64_t total, loop_start, loop_len; /* in samples */
    double pos, step;
    uint32_t duty;
    int pred, index;
    int64_t dec_pos;
    int lpred, lindex;
    int16_t last;
    int rate;
    float pitch_cents;
    uint32_t noise_lfsr;
    double lfo_phase;
    int lfo_delay;
    /* direct (SND_SetupChannelPcm) control */
    int direct, dvol, dshift, dpan, dtimer;
    /* remaster mode */
    const int16_t *hd;
    int hd_up;
    int64_t hd_len; /* remastered wave (hd_up x oversampled), 0 = use the original */
    float sgl, sgr;
    int ginit; /* smoothed channel gains */
    Sbr sbr;
    int sbr_src, dn_on; /* band replication for streamed (direct) channels */
} Chan;

typedef struct {
    int active, wait_note;
    int note_wait, tie, porta, mute, cmp;
    int prg, volume, volume2, pitch_bend, bend_range, pan, ext_pan, extfader, ext_pitch;
    int attack, decay, sustain, release, prio, transpose, porta_key, porta_time, sweep_pitch;
    int mod_type, mod_speed, mod_depth, mod_range, mod_delay;
    uint32_t chmask;
    int32_t wait;
    uint32_t base, cur;
    uint32_t stack[3];
    int loopc[3], depth;
    int last_key;
    int var[16];
} Track;

typedef struct {
    int active, prepared, pause, prio, volume, extfader;
    uint16_t tempo, ratio, counter;
    uint32_t bank, tick;
    int16_t var[16];
    Track tr[NTRACK];
} Player;

static Chan ch[NCH];
static Player pl[NPLAYER];
static int16_t gvar[16];
static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static int audio_open;
static double tick_acc;
static uint32_t shared_ptr;
static int master_vol = 127;
static float user_volume = 1.0f; /* launcher setting */
void pc_snd_set_volume(int percent) {
    user_volume = (percent < 0 ? 0 : percent > 100 ? 100 : percent) / 100.0f;
}

#define LOCK() pthread_mutex_lock(&mtx)
#define UNLOCK() pthread_mutex_unlock(&mtx)

static uint32_t rd8(uint32_t a) {
    return rt_rd8(a);
}
static uint32_t rd16(uint32_t a) {
    return rt_rd8(a) | (rt_rd8(a + 1) << 8);
}
static uint32_t rd32(uint32_t a) {
    return rd8(a) | (rd8(a + 1) << 8) | (rd8(a + 2) << 16) | ((uint32_t)rd8(a + 3) << 24);
} /* not rt_rd32: that polls interrupts, which must only run on the game thread */

/* ---- remaster mode (config.ini RemasterAudio=1, default) ----
   48 kHz float mixing instead of 32768 Hz; the remastered wave bank (data/audio_hd/waves.hd, see remaster.c) played with cubic
   interpolation, sinc interpolation + band replication on the streamed music, smoothed channel gains (no zipper noise at the 192 Hz
   driver tick) and a stereo bus (decorrelated side signal + small room reverb). RemasterAudio=0 is the original DS-accurate mixer. */
static int remaster = -1; /* -1: not initialised yet */
static float opt_width = 0.3f, opt_reverb = 0.6f, opt_bright = 1.0f, opt_denoise = 0.5f;
static Dn *dn_pool[16]; /* noise reducer state per channel (allocated on first use) */
static int preroll = 8192;
static uint8_t *hd_file;
static const int16_t *hd_samples;
static const uint32_t *hd_ents;
static uint32_t hd_count;
typedef struct {
    uint32_t addr, fp;
    int ent;
} HdCache;
static HdCache hd_cache[256];
static float sinc_tab[1024][16]; /* 16-tap windowed sinc, 1024 fractional phases */
static pthread_mutex_t imtx = PTHREAD_MUTEX_INITIALIZER;

static void sinc_init(void) {
    double c = 0.96, beta = 8.0, i0b = pc_bessel_i0(beta);
    for (int ph = 0; ph < 1024; ph++) {
        double fr = ph / 1024.0, sum = 0;
        for (int k = 0; k < 16; k++) {
            double t = fr - (k - 7), a = t * c * 3.14159265358979, sinc = fabs(a) < 1e-9 ? 1.0 : sin(a) / a, u = t / 8.0;
            double win = fabs(u) >= 1 ? 0 : pc_bessel_i0(beta * sqrt(1 - u * u)) / i0b;
            sinc_tab[ph][k] = (float)(c * sinc * win);
            sum += sinc_tab[ph][k];
        }
        for (int k = 0; k < 16; k++)
            sinc_tab[ph][k] = (float)(sinc_tab[ph][k] / sum);
    }
}

static void hd_load(void) {
    char path[1100];
    snprintf(path, sizeof path, "%s/data/audio_hd/waves.hd", pc_game_dir);
    FILE *f = fopen(path, "rb");
    if (!f) {
        char err[256] = "";
        fprintf(stderr, "[audio] building the remastered wave bank (one time) ...\n");
        if (pc_remaster_audio(pc_game_dir, 0, err, sizeof err)) {
            fprintf(stderr, "[audio] remaster failed: %s\n", err);
            return;
        }
        f = fopen(path, "rb");
        if (!f)
            return;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    hd_file = (uint8_t *)malloc((size_t)n);
    if (!hd_file || fread(hd_file, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(hd_file);
        hd_file = 0;
        return;
    }
    fclose(f);
    const uint32_t *h = (const uint32_t *)hd_file;
    if (n < 16 || h[0] != HD_MAGIC || h[1] != 1 || (size_t)n != 16 + (size_t)h[2] * 16 + (size_t)h[3] * 2) {
        fprintf(stderr, "[audio] waves.hd is invalid - delete it to rebuild\n");
        free(hd_file);
        hd_file = 0;
        return;
    }
    hd_count = h[2];
    hd_ents = h + 4;
    hd_samples = (const int16_t *)(hd_file + 16 + (size_t)hd_count * 16);
    fprintf(stderr, "[audio] remastered wave bank: %u waves\n", hd_count);
}

static void bus_init(void);
static void snd_init(void) {
    pthread_mutex_lock(&imtx);
    if (remaster < 0) {
        int on = pc_cfg_int("RemasterAudio", 1);
        if (pc_env->remaster)
            on = atoi(pc_env->remaster);
        if (on) {
            RATE = 48000;
            preroll = 8192;
            opt_width = pc_cfg_int("AudioWidth", 30) / 100.0f;
            opt_reverb = pc_cfg_int("AudioReverb", 60) / 100.0f;
            opt_bright = pc_cfg_int("AudioBright", 100) / 100.0f;
            opt_denoise = pc_cfg_int("AudioDenoise", 50) / 100.0f;
            if (pc_env->audio_denoise)
                opt_denoise = atoi(pc_env->audio_denoise) / 100.0f;
            if (pc_env->audio_width)
                opt_width = atoi(pc_env->audio_width) / 100.0f;
            if (pc_env->audio_reverb)
                opt_reverb = atoi(pc_env->audio_reverb) / 100.0f;
            if (pc_env->audio_bright)
                opt_bright = atoi(pc_env->audio_bright) / 100.0f; /* test overrides */
            sinc_init();
            bus_init();
            hd_load();
        }
        remaster = on != 0;
    }
    pthread_mutex_unlock(&imtx);
}
int pc_snd_rate(void) {
    snd_init();
    return RATE;
}

/* links a note's wave to its remastered version by the CRC of the wave (cached per guest address, re-checked with a fingerprint) */
static void hd_attach(Chan *c, uint32_t wd) {
    if (!hd_ents)
        return;
    uint32_t nbytes = (rd16(wd + 6) + rd32(wd + 8)) * 4;
    if (nbytes == 0 || nbytes > 0x400000)
        return;
    uint32_t fp = 0;
    for (int j = 0; j < 12; j++)
        fp = fp * 131 + rd8(wd + j);
    for (int j = 0; j < 32; j++)
        fp = fp * 131 + rd8(wd + 12 + (uint32_t)((uint64_t)(nbytes - 1) * j / 31));
    HdCache *h = &hd_cache[(wd >> 2) & 255];
    int ent;
    if (h->addr == wd && h->fp == fp)
        ent = h->ent;
    else {
        uint32_t crc = 0xffffffffu;
        for (uint32_t k = 0; k < 12 + nbytes; k++)
            crc = dsp_crc_byte(crc, (uint8_t)rd8(wd + k));
        crc = ~crc;
        ent = -1;
        for (uint32_t e = 0; e < hd_count; e++)
            if (hd_ents[e * 4] == crc) {
                ent = (int)e;
                break;
            }
        h->addr = wd;
        h->fp = fp;
        h->ent = ent;
        if (pc_env->trace_hd)
            fprintf(stderr, "[hd] wave at %08x crc %08x -> %s\n", wd, crc, ent < 0 ? "MISSING (original used)" : "remastered");
    }
    if (ent < 0)
        return;
    const uint32_t *e = hd_ents + ent * 4;
    c->hd = hd_samples + e[1];
    c->hd_len = e[2];
    c->hd_up = (int)e[3];
}

/* ---- conversions ---- */
static int cnv_attack(int a) {
    return a >= 109 ? 127 - a : 255 - a;
}
static int cnv_fall(int f) {
    if (f == 127)
        return 0xffff;
    if (f == 126)
        return 0x3c00;
    if (f < 50)
        return f * 2 + 1;
    return 0x1e00 / (126 - f);
}
static int cnv_sust(int s) {
    if (s >= 127)
        return 0;
    if (s <= 0)
        return SILENT;
    return (int)(40.0 * log10(s / 127.0) / 0.125 * 128.0);
}
static float ampl_gain(int a) {
    return a <= SILENT ? 0.0f : (float)pow(10.0, a * 0.000048828);
}
static float sq(int v) {
    float f = v / 127.0f;
    if (f < 0)
        f = 0;
    if (f > 1)
        f = 1;
    return f * f;
}
static float db_gain(int units) {
    return (float)pow(10.0, units * 0.00625);
}

/* ---- instrument lookup (snd_bank.c: SND_ReadInstData) ---- */
typedef struct {
    int type, wave0, wave1, orig, a, d, s, r, pan;
} Inst;
static int read_inst(uint32_t bank, int prg, int key, Inst *o) {
    if (!bank || prg < 0 || (uint32_t)prg >= rd32(bank + 56))
        return 0;
    uint32_t ofs = rd32(bank + 60 + prg * 4);
    int type = ofs & 0xff;
    ofs >>= 8;
    uint32_t p = bank + ofs;
    if (type == 0x10) {
        int mn = rd8(p), mx = rd8(p + 1);
        if (key < mn || key > mx)
            return 0;
        p += 2 + (key - mn) * 12;
        type = rd8(p);
        p += 2;
    } else if (type == 0x11) {
        int i = 0;
        while (key > (int)rd8(p + i)) {
            if (++i >= 8)
                return 0;
        }
        p += 8 + i * 12;
        type = rd8(p);
        p += 2;
    } else if (type == 0 || type > 5)
        return 0;
    else {}
    if (type == 0 || type > 5)
        return 0;
    o->type = type;
    o->wave0 = rd16(p);
    o->wave1 = rd16(p + 2);
    o->orig = rd8(p + 4);
    o->a = rd8(p + 5);
    o->d = rd8(p + 6);
    o->s = rd8(p + 7);
    o->r = rd8(p + 8);
    o->pan = rd8(p + 9);
    return 1;
}
static uint32_t wave_data(uint32_t bank, int arc, int idx) {
    if (arc < 0 || arc > 3)
        return 0;
    uint32_t wa = rd32(bank + 24 + arc * 8);
    if (!wa)
        return 0;
    if ((uint32_t)idx >= rd32(wa + 56))
        return 0;
    return wa + rd32(wa + 60 + idx * 4);
}

/* ---- channels ---- */
static void chan_setup_wave(Chan *c, uint32_t wd) {
    c->format = rd8(wd);
    c->loop = rd8(wd + 1);
    c->rate = (int)rd16(wd + 2);
    uint32_t ls = rd16(wd + 6), ll = rd32(wd + 8);
    c->data = wd + 12;
    if (c->format == 0) {
        c->loop_start = ls * 4;
        c->loop_len = ll * 4;
        c->total = c->loop_start + c->loop_len;
    } else if (c->format == 1) {
        c->loop_start = ls * 2;
        c->loop_len = ll * 2;
        c->total = c->loop_start + c->loop_len;
    } else {
        c->pred = (int16_t)rd16(c->data);
        c->index = rd16(c->data + 2) & 127;
        if (c->index > 88)
            c->index = 88;
        c->data += 4;
        c->loop_start = ((int64_t)ls - 1) * 8;
        if (c->loop_start < 0)
            c->loop_start = 0;
        c->loop_len = ll * 8;
        c->total = c->loop_start + c->loop_len;
    }
    c->pos = 0;
    c->dec_pos = 0;
    c->last = 0;
    c->lpred = c->pred;
    c->lindex = c->index;
    if (remaster > 0 && !c->direct)
        hd_attach(c, wd);
}

static const int idx_tab[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
static const int step_tab[89] = {7,    8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,   28,
                                 31,   34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,  118,
                                 130,  143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,  494,
                                 544,  598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878, 2066,
                                 2272, 2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845, 8630,
                                 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

static int sample_at(Chan *c, int64_t i) {
    if (c->format == 0)
        return (int8_t)rd8(c->data + (uint32_t)i) * 256;
    if (c->format == 1)
        return (int16_t)rd16(c->data + (uint32_t)i * 2);
    while (c->dec_pos <= i) { /* IMA-ADPCM decodes sequentially */
        if (c->dec_pos == c->loop_start) {
            c->lpred = c->pred;
            c->lindex = c->index;
        }
        uint32_t b = rd8(c->data + (uint32_t)(c->dec_pos >> 1));
        int n = (c->dec_pos & 1) ? b >> 4 : b & 15;
        int step = step_tab[c->index], diff = step >> 3;
        if (n & 1)
            diff += step >> 2;
        if (n & 2)
            diff += step >> 1;
        if (n & 4)
            diff += step;
        c->pred += (n & 8) ? -diff : diff;
        if (c->pred > 32767)
            c->pred = 32767;
        if (c->pred < -32768)
            c->pred = -32768;
        c->index += idx_tab[n & 7];
        if (c->index < 0)
            c->index = 0;
        if (c->index > 88)
            c->index = 88;
        c->last = (int16_t)c->pred;
        c->dec_pos++;
    }
    return c->last;
}

static void chan_stop(Chan *c) {
    c->active = 0;
    c->direct = 0;
}

static int alloc_channel(uint32_t mask, int type, int prio) {
    int lo = type == T_PSG ? 8 : type == T_NOISE ? 14 : 0, hi = type == T_PSG ? 13 : type == T_NOISE ? 15 : 15;
    int best = -1, bestp = prio;
    for (int i = lo; i <= hi; i++) {
        if (!(mask & (1u << i)) || ch[i].locked)
            continue;
        if (!ch[i].active)
            return i;
        int p = ch[i].env == E_RELEASE ? 1 : ch[i].prio;
        if (p < bestp) {
            bestp = p;
            best = i;
        }
    }
    return best;
}

/* ---- sequence engine ---- */
static void track_reset(Track *t) {
    memset(t, 0, sizeof *t);
    t->volume = 127;
    t->volume2 = 127;
    t->bend_range = 2;
    t->prio = 64;
    t->note_wait = 1;
    t->attack = t->decay = t->sustain = t->release = 255;
    t->mod_speed = 16;
    t->mod_depth = 0;
    t->mod_range = 1;
    t->chmask = 0xffff;
    t->porta_time = 0;
}

static int32_t read_var(uint32_t *cur) {
    int32_t v = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t b = rd8((*cur)++);
        v = (v << 7) | (b & 0x7f);
        if (!(b & 0x80))
            break;
    }
    return v;
}

static int16_t *var_ptr(Player *p, Track *t, int n) {
    static int16_t dummy;
    if (n < 16)
        return &p->var[n];
    if (n < 32)
        return &gvar[n - 16];
    if (n < 48) {
        dummy = (int16_t)t->var[n - 32];
        return &dummy;
    }
    return &dummy;
}

static void note_on(Player *p, int pi, Track *t, int ti, int key, int vel, int len) {
    (void)pi;
    key += t->transpose;
    if (key < 0)
        key = 0;
    if (key > 127)
        key = 127;
    Inst in;
    if (!read_inst(p->bank, t->prg, key, &in))
        return;
    int type = in.type == 2 ? T_PSG : in.type == 3 ? T_NOISE : T_PCM;
    uint32_t wd = 0;
    if (in.type == 1) {
        wd = wave_data(p->bank, in.wave1, in.wave0);
        if (!wd)
            return;
    } else if (in.type == 4) {
        wd = in.wave0 | ((uint32_t)in.wave1 << 16);
        if (!wd)
            return;
    } else if (in.type == 5)
        return;
    if (t->tie && t->last_key >= 0 && t->porta == 0) { /* legato: extend the previous note of this track if it is still sounding */
        for (int i = 0; i < NCH; i++)
            if (ch[i].active && ch[i].owner_player == pi && ch[i].owner_track == ti && ch[i].env != E_RELEASE) {
                ch[i].key = key;
                ch[i].len = len;
                t->last_key = key;
                return;
            }
    }
    int cn = alloc_channel(t->chmask & 0xffff & 0xffff, type, t->prio);
    if (cn < 0)
        return;
    Chan *c = &ch[cn];
    memset(c, 0, sizeof *c);
    c->active = 1;
    c->type = type;
    c->prio = t->prio;
    c->owner_player = pi;
    c->owner_track = ti;
    c->key = key;
    c->orig_key = in.orig;
    c->velocity = vel;
    c->len = len > 0 ? len : -1; /* length 0: held until the (non-looping) wave ends */
    c->pan = in.pan;
    c->noise_lfsr = 0x7fff;
    int a = t->attack != 255 ? t->attack : in.a, d = t->decay != 255 ? t->decay : in.d, s = t->sustain != 255 ? t->sustain : in.s,
        r = t->release != 255 ? t->release : in.r;
    c->attack_rate = cnv_attack(a);
    c->decay_rate = cnv_fall(d);
    c->sustain_level = cnv_sust(s);
    c->release_rate = cnv_fall(r);
    c->ampl = SILENT;
    c->env = E_ATTACK;
    c->duty = in.wave0 & 7;
    c->lfo_delay = t->mod_delay;
    c->ampl =
        (int)((int64_t)c->ampl * c->attack_rate /
              256); /* the channel update that follows the note-on runs the first envelope step before any release (one-tick notes would otherwise never become audible) */
    if (c->ampl >= -1) {
        c->ampl = 0;
        c->env = E_DECAY;
    }
    if (type == T_PCM)
        chan_setup_wave(c, wd);
    {
        static int dbg = -1, shown;
        if (dbg < 0)
            dbg = pc_env->trace_notes ? atoi(pc_env->trace_notes) : 0;
        if (dbg && (int)pc_frame >= dbg && shown++ < 100000) {
            Chan tmp = *c;
            int mx = 0;
            if (type == T_PCM) {
                chan_setup_wave(&tmp, wd);
                for (int64_t k = 0; k < tmp.total && k < 4000; k++) {
                    int v = sample_at(&tmp, k);
                    if (v < 0)
                        v = -v;
                    if (v > mx)
                        mx = v;
                }
            }
            fprintf(stderr, "[wavepeak] %d\n", mx);
        }
        if (dbg && (int)pc_frame >= dbg && shown < 100001)
            fprintf(stderr,
                    "[note] player %d trk %d prg %d key %d vel %d len %d inst type %d wave %d/%d orig %d adsr %d %d %d %d -> ch %d fmt %d "
                    "rate %d total %lld loop %d/%lld step %.3f\n",
                    pi, ti, t->prg, key, vel, len, in.type, in.wave0, in.wave1, in.orig, in.a, in.d, in.s, in.r, cn, c->format, c->rate,
                    (long long)c->total, c->loop, (long long)c->loop_start, c->step);
    }
    t->last_key = key;
}

static void release_channels(int pi, int ti) {
    for (int i = 0; i < NCH; i++)
        if (ch[i].active && ch[i].owner_player == pi && (ti < 0 || ch[i].owner_track == ti) && !ch[i].direct) {
            ch[i].env = E_RELEASE;
            ch[i].len = 0;
        }
}

static void stop_player(int pi) {
    Player *p = &pl[pi];
    p->active = 0;
    p->prepared = 0;
    release_channels(pi, -1);
    for (int t = 0; t < NTRACK; t++)
        p->tr[t].active = 0;
}

static void prepare_seq(int pi, uint32_t base, uint32_t offset, uint32_t bank) {
    Player *p = &pl[pi];
    stop_player(pi);
    p->prepared = 1;
    p->volume = 127;
    p->extfader = 0;
    p->bank = bank;
    p->tempo = 120;
    p->ratio = 256;
    p->counter = 240;
    p->tick = 0;
    p->pause = 0;
    if (!p->prio)
        p->prio = 64;
    for (int i = 0; i < NTRACK; i++)
        track_reset(&p->tr[i]);
    p->tr[0].active = 1;
    p->tr[0].base = base;
    p->tr[0].cur = base + offset;
    if (pc_env->trace_seq) {
        fprintf(stderr, "[seq] player %d base %08x off %x bank %08x:", pi, base, offset, bank);
        for (int k = 0; k < 40; k++)
            fprintf(stderr, " %02x", rd8(base + offset + k));
        fputc('\n', stderr);
    }
    p->tr[0].last_key = -1;
    for (int i = 0; i < 16; i++)
        p->var[i] = -1;
}

/* executes the commands of one track for one sequence tick */
static void track_tick(Player *p, int pi, Track *t, int ti) {
    if (!t->active)
        return;
    if (t->wait > 0)
        t->wait--;
    int guard = 0;
    while (t->active && t->wait == 0 && guard++ < 2000) {
        uint32_t cmd = rd8(t->cur++);
        int prefix = 0;
        int rnd_lo = 0, rnd_hi = 0;
        int32_t var_val = 0;
        int executes = 1;
        if (cmd == 0xa2) {
            executes = t->cmp;
            cmd = rd8(t->cur++);
        } /* if: next command only runs when the compare flag is set */
        if (cmd == 0xa0) {
            prefix = 1;
            rnd_lo = (int16_t)rd16(t->cur);
            rnd_hi = (int16_t)rd16(t->cur + 2);
            t->cur += 4;
            cmd = rd8(t->cur++);
            int span = rnd_hi - rnd_lo + 1;
            if (span < 1)
                span = 1;
            var_val = rnd_lo + rand() % span;
        } else if (cmd == 0xa1) {
            prefix = 1;
            int vn = rd8(t->cur++);
            var_val = *var_ptr(p, t, vn);
            cmd = rd8(t->cur++);
        }
#define ARG_U8() (prefix ? (int)var_val : (int)rd8(t->cur++))
#define ARG_S16() (prefix ? (int)var_val : (int)(int16_t)(t->cur += 2, rd16(t->cur - 2)))
        if (cmd < 0x80) { /* note */
            int vel = rd8(t->cur++);
            int len = prefix ? (int)var_val : read_var(&t->cur);
            if (!prefix) {}
            if (executes) {
                if (!t->mute)
                    note_on(p, pi, t, ti, (int)cmd, vel, len);
                if (t->note_wait)
                    t->wait = len;
            }
            continue;
        }
        switch (cmd) {
            case 0x80: {
                int v = prefix ? (int)var_val : read_var(&t->cur);
                if (executes)
                    t->wait = v;
                break;
            }
            case 0x81: {
                int v = prefix ? (int)var_val : read_var(&t->cur);
                if (executes)
                    t->prg = v;
                break;
            }
            case 0x93: {
                int tn = rd8(t->cur++);
                uint32_t o = rd8(t->cur) | (rd8(t->cur + 1) << 8) | (rd8(t->cur + 2) << 16);
                t->cur += 3;
                if (executes && tn < NTRACK) {
                    Track *n = &p->tr[tn];
                    track_reset(n);
                    n->active = 1;
                    n->base = t->base;
                    n->cur = t->base + o;
                    n->last_key = -1;
                    n->prg = t->prg;
                }
                break;
            }
            case 0x94: {
                uint32_t o = rd8(t->cur) | (rd8(t->cur + 1) << 8) | (rd8(t->cur + 2) << 16);
                t->cur += 3;
                if (executes)
                    t->cur = t->base + o;
                break;
            }
            case 0x95: {
                uint32_t o = rd8(t->cur) | (rd8(t->cur + 1) << 8) | (rd8(t->cur + 2) << 16);
                t->cur += 3;
                if (executes && t->depth < 3) {
                    t->stack[t->depth] = t->cur;
                    t->loopc[t->depth] = -1;
                    t->depth++;
                    t->cur = t->base + o;
                }
                break;
            }
            case 0xb0:
            case 0xb1:
            case 0xb2:
            case 0xb3:
            case 0xb4:
            case 0xb5:
            case 0xb6:
            case 0xb8:
            case 0xb9:
            case 0xba:
            case 0xbb:
            case 0xbc:
            case 0xbd: {
                int vn = rd8(t->cur++);
                int v = ARG_S16();
                if (!executes)
                    break;
                int16_t *vp = var_ptr(p, t, vn);
                int cur = *vp, r = cur;
                switch (cmd) {
                    case 0xb0: r = v; break;
                    case 0xb1: r = cur + v; break;
                    case 0xb2: r = cur - v; break;
                    case 0xb3: r = cur * v; break;
                    case 0xb4:
                        if (v)
                            r = cur / v;
                        break;
                    case 0xb5: r = v >= 0 ? cur << v : cur >> -v; break;
                    case 0xb6: {
                        int neg = v < 0;
                        int m = neg ? -v : v;
                        r = m ? rand() % (m + 1) : 0;
                        if (neg)
                            r = -r;
                        break;
                    }
                    case 0xb8: t->cmp = cur == v; break;
                    case 0xb9: t->cmp = cur >= v; break;
                    case 0xba: t->cmp = cur > v; break;
                    case 0xbb: t->cmp = cur <= v; break;
                    case 0xbc: t->cmp = cur < v; break;
                    case 0xbd: t->cmp = cur != v; break;
                }
                if (cmd < 0xb8) {
                    if (vn < 32)
                        *vp = (int16_t)r;
                    else if (vn < 48)
                        t->var[vn - 32] = r;
                }
                break;
            }
            case 0xc0: {
                int v = ARG_U8();
                if (executes)
                    t->pan = v - 64;
                break;
            }
            case 0xc1: {
                int v = ARG_U8();
                if (executes)
                    t->volume = v;
                break;
            }
            case 0xc2: {
                int v = ARG_U8();
                if (executes)
                    p->volume = v;
                break;
            }
            case 0xc3: {
                int v = ARG_U8();
                if (executes)
                    t->transpose = (int8_t)v;
                break;
            }
            case 0xc4: {
                int v = ARG_U8();
                if (executes)
                    t->pitch_bend = (int8_t)v;
                break;
            }
            case 0xc5: {
                int v = ARG_U8();
                if (executes)
                    t->bend_range = v;
                break;
            }
            case 0xc6: {
                int v = ARG_U8();
                if (executes)
                    t->prio = v;
                break;
            }
            case 0xc7: {
                int v = ARG_U8();
                if (executes)
                    t->note_wait = v;
                break;
            }
            case 0xc8: {
                int v = ARG_U8();
                if (executes) {
                    t->tie = v;
                    if (!v)
                        release_channels(pi, ti);
                }
                break;
            }
            case 0xc9: {
                int v = ARG_U8();
                if (executes) {
                    t->porta_key = v + t->transpose;
                    t->porta = 1;
                }
                break;
            }
            case 0xca: {
                int v = ARG_U8();
                if (executes)
                    t->mod_depth = v;
                break;
            }
            case 0xcb: {
                int v = ARG_U8();
                if (executes)
                    t->mod_speed = v;
                break;
            }
            case 0xcc: {
                int v = ARG_U8();
                if (executes)
                    t->mod_type = v;
                break;
            }
            case 0xcd: {
                int v = ARG_U8();
                if (executes)
                    t->mod_range = v;
                break;
            }
            case 0xce: {
                int v = ARG_U8();
                if (executes)
                    t->porta = v;
                break;
            }
            case 0xcf: {
                int v = ARG_U8();
                if (executes)
                    t->porta_time = v;
                break;
            }
            case 0xd0: {
                int v = ARG_U8();
                if (executes)
                    t->attack = v;
                break;
            }
            case 0xd1: {
                int v = ARG_U8();
                if (executes)
                    t->decay = v;
                break;
            }
            case 0xd2: {
                int v = ARG_U8();
                if (executes)
                    t->sustain = v;
                break;
            }
            case 0xd3: {
                int v = ARG_U8();
                if (executes)
                    t->release = v;
                break;
            }
            case 0xd4: {
                int v = ARG_U8();
                if (executes && t->depth < 3) {
                    t->stack[t->depth] = t->cur;
                    t->loopc[t->depth] = v;
                    t->depth++;
                }
                break;
            }
            case 0xd5: {
                int v = ARG_U8();
                if (executes)
                    t->volume2 = v;
                break;
            }
            case 0xd6: {
                (void)ARG_U8();
                break;
            }
            case 0xd7: {
                int v = ARG_U8();
                if (executes)
                    t->mute = v;
                break;
            }
            case 0xe0: {
                int v = ARG_S16();
                if (executes)
                    t->mod_delay = v;
                break;
            }
            case 0xe1: {
                int v = ARG_S16();
                if (executes)
                    p->tempo = (uint16_t)v;
                break;
            }
            case 0xe3: {
                int v = ARG_S16();
                if (executes)
                    t->sweep_pitch = v;
                break;
            }
            case 0xfc:
                if (executes && t->depth > 0 && t->loopc[t->depth - 1] >= 0) {
                    int d = t->depth - 1;
                    if (t->loopc[d] != 0 && --t->loopc[d] == 0)
                        t->depth--;
                    else
                        t->cur = t->stack[d];
                }
                break;
            case 0xfd:
                if (executes && t->depth > 0) {
                    t->depth--;
                    t->cur = t->stack[t->depth];
                }
                break;
            case 0xfe: t->cur += 2; break; /* track allocation mask: all tracks are available */
            case 0xff:
                if (executes)
                    t->active = 0;
                break;
            default: break;
        }
    }
}

static void player_tick(int pi) {
    Player *p = &pl[pi];
    if (!p->active || p->pause)
        return;
    p->counter += (uint16_t)((uint32_t)p->tempo * p->ratio / 256);
    while (p->counter >= 240) {
        p->counter -= 240;
        p->tick++;
        int any = 0;
        for (int i = 0; i < NTRACK; i++) {
            track_tick(p, pi, &p->tr[i], i);
            any |= p->tr[i].active;
        }
        /* note lengths */
        for (int c = 0; c < NCH; c++)
            if (ch[c].active && ch[c].owner_player == pi && !ch[c].direct && ch[c].env != E_RELEASE && ch[c].len > 0 && --ch[c].len == 0) {
                if (!p->tr[ch[c].owner_track].tie)
                    ch[c].env = E_RELEASE;
            }
        if (!any) {
            p->active = 0;
            break;
        } /* tracks finished: the player is idle but its notes keep sounding */
    }
}

/* ---- per driver tick: envelopes, gains, steps ---- */
/* PC_TRACE_STREAM=1: for the looping direct channel (the game's streamed music) report, every time playback enters a half of the ring
   buffer, whether the game has refilled that half since it was last played (stale = the refill came too late) */
static void trace_stream(void) {
    static int on = -1;
    static uint32_t sum[4];
    static int half_prev = -1, stale, fresh;
    if (on < 0)
        on = pc_env->trace_stream != 0;
    if (!on)
        return;
    for (int i = 0; i < NCH; i++) {
        Chan *c = &ch[i];
        if (!c->active || !c->direct || !c->loop || c->format != 1)
            continue;
        int half = (int)(c->pos * 4 / c->total);
        if (half > 3)
            half = 3;
        if (half != half_prev) {
            uint32_t h = 0;
            int64_t base = half * (c->total / 4);
            for (int k = 0; k < c->total / 4; k += 3)
                h = h * 31 + rd16(c->data + (uint32_t)(base + k) * 2);
            if (half_prev >= 0) {
                if (h == sum[half] && h != 0)
                    stale++;
                else
                    fresh++;
            }
            sum[half] = h;
            half_prev = half;
            if ((stale + fresh) % 20 == 0)
                fprintf(stderr, "[stream] f%u entered quarter %d: fresh %d stale %d (rate step %.3f)\n", pc_frame, half, fresh, stale,
                        c->step);
        }
    }
}

static void channels_update(void) {
    trace_stream();
    for (int i = 0; i < NCH; i++) {
        Chan *c = &ch[i];
        if (!c->active || c->direct)
            continue;
        switch (c->env) {
            case E_ATTACK:
                c->ampl = (int)((int64_t)c->ampl * c->attack_rate / 256);
                if (c->ampl >= -1) {
                    c->ampl = 0;
                    c->env = E_DECAY;
                }
                break;
            case E_DECAY:
                c->ampl -= c->decay_rate;
                if (c->ampl <= c->sustain_level) {
                    c->ampl = c->sustain_level;
                    c->env = E_SUSTAIN;
                }
                break;
            case E_SUSTAIN: break;
            case E_RELEASE:
                c->ampl -= c->release_rate;
                if (c->ampl <= SILENT)
                    chan_stop(c);
                break;
        }
        if (!c->active)
            continue;
        Player *p = &pl[c->owner_player];
        Track *t = &p->tr[c->owner_track];
        c->gain_track = sq(c->velocity) * sq(t->volume) * sq(t->volume2) * sq(p->volume) * db_gain(t->extfader + p->extfader);
        int pan = 64 + t->pan + t->ext_pan + (c->pan - 64);
        if (pan < 0)
            pan = 0;
        if (pan > 127)
            pan = 127;
        c->duty = c->duty;
        c->dpan = pan;
        float semis = (float)(c->key - c->orig_key) + t->pitch_bend * t->bend_range / 127.0f + t->ext_pitch / 64.0f;
        if (t->mod_depth && t->mod_type == 0) {
            if (c->lfo_delay > 0)
                c->lfo_delay--;
            else {
                c->lfo_phase += t->mod_speed * 64.0 / 65536.0;
                semis += (float)sin(c->lfo_phase * 6.2831853) * t->mod_depth / 127.0f * t->mod_range;
            }
        }
        double f = pow(2.0, semis / 12.0);
        if (c->type == T_PCM)
            c->step = c->rate * f / RATE;
        else {
            double hz = 440.0 * pow(2.0, (c->key - 69 + t->pitch_bend * t->bend_range / 127.0f) / 12.0);
            c->step = (c->type == T_PSG ? hz * 8.0 : hz * 64.0) / RATE;
        }
    }
}

/* ---- remaster mixer ---- */
/* stereo bus: (1) a decorrelated, high-passed copy of the mid signal is added to one side and subtracted from the other, which widens
   the image and cancels in mono; (2) a small Freeverb-style room fed from the mid signal. Neither touches the dry signal's timing. */
#define AP_N 3
#define CB_N 8
#define RAP_N 4
typedef struct {
    float *b;
    int n, i;
} Dly;
static Dly wap[AP_N], rcomb[2][CB_N], rap[2][RAP_N];
static float rstore[2][CB_N];
static Bq side_hp;
static Dly dly_make(int n) {
    Dly d;
    d.n = n < 1 ? 1 : n;
    d.i = 0;
    d.b = (float *)calloc((size_t)d.n, sizeof(float));
    return d;
}
static void bus_init(void) {
    static const int ap_len[AP_N] = {61, 101, 163}; /* samples at 48 kHz */
    static const int cb_len[CB_N] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617},
                     rap_len[RAP_N] = {556, 441, 341, 225}; /* Freeverb tunings at 44.1 kHz */
    for (int i = 0; i < AP_N; i++)
        wap[i] = dly_make(ap_len[i] * RATE / 48000);
    for (int c = 0; c < 2; c++) {
        for (int i = 0; i < CB_N; i++)
            rcomb[c][i] = dly_make((cb_len[i] + c * 23) * RATE / 44100);
        for (int i = 0; i < RAP_N; i++)
            rap[c][i] = dly_make((rap_len[i] + c * 23) * RATE / 44100);
    }
    bq_design(&side_hp, 1, 250.0, RATE, 0.707);
}
static float allpass(Dly *d, float in, float g) {
    float o = d->b[d->i];
    float y = -in * g + o;
    d->b[d->i] = in + o * g;
    if (++d->i >= d->n)
        d->i = 0;
    return y;
}
static void bus_run(float *l, float *r) {
    float m = 0.5f * (*l + *r);
    if (opt_width > 0) {
        float s = m;
        for (int i = 0; i < AP_N; i++)
            s = allpass(&wap[i], s, 0.6f);
        s = bq_run(&side_hp, s) * opt_width * 0.8f;
        *l += s;
        *r -= s;
    }
    if (opt_reverb > 0) {
        float in = (*l + *r) * 0.015f, w[2];
        for (int c = 0; c < 2; c++) {
            float acc = 0;
            for (int i = 0; i < CB_N; i++) {
                Dly *d = &rcomb[c][i];
                float o = d->b[d->i];
                rstore[c][i] = o * 0.75f + rstore[c][i] * 0.25f;
                d->b[d->i] = in + rstore[c][i] * 0.84f;
                if (++d->i >= d->n)
                    d->i = 0;
                acc += o;
            }
            for (int i = 0; i < RAP_N; i++)
                acc = allpass(&rap[c][i], acc, 0.5f);
            w[c] = acc;
        }
        *l += w[0] * opt_reverb;
        *r += w[1] * opt_reverb;
    }
}
static inline float soft_limit(float x) {
    float a = fabsf(x);
    if (a <= 0.8f)
        return x;
    float y = 0.8f + 0.2f * tanhf((a - 0.8f) / 0.2f);
    return x < 0 ? -y : y;
}

static inline float hd_at(const Chan *c, int64_t i) {
    if (i < 0)
        return 0.0f;
    if (i >= c->hd_len) {
        if (!c->loop || c->loop_len <= 0)
            return 0.0f;
        int64_t ls = c->loop_start * c->hd_up, ll = c->loop_len * c->hd_up;
        i = ls + (i - ls) % ll;
        if (i >= c->hd_len)
            return 0.0f;
    }
    return c->hd[i] * (1.0f / 32768.0f);
}
static float hd_sample(const Chan *c, double pos) { /* 4-point cubic Hermite on the oversampled wave */
    double x = pos * c->hd_up;
    int64_t i = (int64_t)x;
    float f = (float)(x - (double)i);
    float y0 = hd_at(c, i - 1), y1 = hd_at(c, i), y2 = hd_at(c, i + 1), y3 = hd_at(c, i + 2);
    float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}
static inline float raw_at(const Chan *c, int64_t i) {
    if (c->loop) {
        i %= c->total;
        if (i < 0)
            i += c->total;
    } else if (i < 0 || i >= c->total)
        return 0.0f;
    return c->format == 0 ? (int8_t)rd8(c->data + (uint32_t)i) / 128.0f : (int16_t)rd16(c->data + (uint32_t)i * 2) / 32768.0f;
}
static float stream_sample(const Chan *c, double pos) { /* streamed (direct) channel: 4-point cubic Hermite */
    int64_t i = (int64_t)pos;
    float f = (float)(pos - (double)i);
    float y0 = raw_at(c, i - 1), y1 = raw_at(c, i), y2 = raw_at(c, i + 1), y3 = raw_at(c, i + 2);
    float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}

/* ---- Master OST Audio Streaming (48 kHz Studio Masters from Prince of Persia 2008) ---- */
typedef struct {
    uint32_t strm_id;
    char filename[64];
    long long loop_start_frame, end_frame; /* from the track list; end_frame 0: play to the end of the file */
    long long file_frames, total_frames;   /* known once the master is loaded */
    int16_t *samples;
} MasterTrack;

#define MUSIC_CHANNEL 15 /* the direct channel whose stream the HD masters replace */
#define MAX_MASTER_TRACKS 128
static MasterTrack master_tracks[MAX_MASTER_TRACKS];
static int n_master_tracks = -1;

/* data/audio_hd/music_tracks.csv (from config/audio/): strm_id,file,loop_start_frame[,end_frame] */
static void load_track_list(void) {
    if (n_master_tracks >= 0)
        return;
    n_master_tracks = 0;
    char path[1200], line[256];
    snprintf(path, sizeof path, "%s/data/audio_hd/music_tracks.csv", pc_game_dir);
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "[audio_hd] no track list %s: the game's own music plays\n", path);
        return;
    }
    while (n_master_tracks < MAX_MASTER_TRACKS && fgets(line, sizeof line, f)) {
        MasterTrack *t = &master_tracks[n_master_tracks];
        if (line[0] != '#' && sscanf(line, "%u,%63[^,],%lld,%lld", &t->strm_id, t->filename, &t->loop_start_frame, &t->end_frame) >= 3)
            n_master_tracks++;
    }
    fclose(f);
}

static int pending_master_track = -1;
static int active_master_track = -1;
static int64_t hd_music_pos = 0;
static int hd_music_active = 0;

/* the length to play: the whole file, or up to the track list's end_frame */
static void set_master_length(MasterTrack *t, long long file_frames) {
    t->file_frames = file_frames;
    t->total_frames = t->end_frame > 0 && t->end_frame < file_frames ? t->end_frame : file_frames;
    if (t->loop_start_frame < 0 || t->loop_start_frame >= t->total_frames)
        t->loop_start_frame = 0;
}

static void load_master_track(MasterTrack *t) {
    if (t->samples)
        return;
    for (int i = 0; i < n_master_tracks; i++) {
        if (master_tracks[i].samples && strcmp(master_tracks[i].filename, t->filename) == 0) {
            set_master_length(t, master_tracks[i].file_frames);
            t->samples = master_tracks[i].samples;
            return;
        }
    }
    char path[1200];
    snprintf(path, sizeof path, "%s/data/audio_hd/music_masters/%s", pc_game_dir, t->filename);
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[audio_hd] failed to open master: %s\n", path);
        return;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 12, SEEK_SET);
    uint32_t data_size = 0;
    while (ftell(f) + 8 <= fsize) {
        char chunk_id[4];
        uint32_t chunk_sz = 0;
        if (fread(chunk_id, 1, 4, f) != 4 || fread(&chunk_sz, 4, 1, f) != 1)
            break;
        if (memcmp(chunk_id, "data", 4) == 0) {
            data_size = chunk_sz;
            break;
        }
        fseek(f, chunk_sz, SEEK_CUR);
    }
    if (!data_size) {
        fclose(f);
        return;
    }
    t->samples = (int16_t *)malloc(data_size);
    if (!t->samples || fread(t->samples, 1, data_size, f) != data_size) {
        if (t->samples) {
            free(t->samples);
            t->samples = 0;
        }
        fclose(f);
        return;
    }
    fclose(f);
    set_master_length(t, data_size / 4);
    fprintf(stderr, "[audio_hd] loaded 48kHz stereo master: %s (%lld frames, %.2fs)\n", t->filename, (long long)t->total_frames,
            (double)t->total_frames / 48000.0);
}

void pc_snd_start_bgm(uint32_t strm_id) {
    if (remaster <= 0)
        return;
    load_track_list();
    int matched = -1;
    for (int i = 0; i < n_master_tracks; i++) {
        if (master_tracks[i].strm_id == strm_id) {
            matched = i;
            break;
        }
    }
    if (matched >= 0) {
        pthread_mutex_lock(&mtx);
        pending_master_track = matched;
        load_master_track(&master_tracks[matched]);
        active_master_track = matched;
        hd_music_pos = 0;
        hd_music_active = 1;
        pthread_mutex_unlock(&mtx);
        fprintf(stderr, "[audio_hd] BGM triggered (STRM %u): %s (frames %lld, loop %lld)\n", strm_id, master_tracks[matched].filename,
                (long long)master_tracks[matched].total_frames, (long long)master_tracks[matched].loop_start_frame);
    }
}

static void mix_hd(int16_t *out, int n, int produce) {
    float tl[NCH], tr[NCH];
    static int nodirect = -1;
    if (nodirect < 0)
        nodirect = pc_env->nodirect != 0;
    for (int i = 0; i < NCH; i++) {
        Chan *c = &ch[i];
        if (!c->active || !produce)
            continue;
        float g, gl, gr;
        if (c->direct) {
            g = sq(c->dvol) * (c->dshift == 3 ? 0.25f : 1.0f);
            gl = (127 - c->dpan) / 127.0f;
            gr = c->dpan / 127.0f;
        } else {
            g = c->gain_track * ampl_gain(c->ampl);
            float a = c->dpan / 127.0f * 1.5707963f;
            gl = cosf(a);
            gr = sinf(a);
        }
        tl[i] = g * gl;
        tr[i] = g * gr;
        if (!c->ginit) {
            c->sgl = tl[i];
            c->sgr = tr[i];
            c->ginit = 1;
        }
        if (c->direct) {
            int src = c->dtimer ? (int)(16756991.0 / c->dtimer) : 0;
            if (src != c->sbr_src) {
                c->sbr_src = src;
                c->dn_on = 0;
                sbr_init(&c->sbr, RATE, src, opt_bright);
            }
        }
    }
    const float coef = 1.0f - expf(-1.0f / (0.001f * RATE)); /* 1 ms gain smoothing */
    for (int s = 0; s < n; s++) {
        float l = 0, r = 0;
        float ml_music = 0, mr_music = 0;
        for (int i = 0; i < NCH; i++) {
            Chan *c = &ch[i];
            if (!c->active)
                continue;
            if (nodirect && c->direct) {
                c->pos += c->step;
                continue;
            }
            if (i == MUSIC_CHANNEL && c->direct && hd_music_active && active_master_track >= 0) {
                MasterTrack *mt = &master_tracks[active_master_track];
                if (mt->samples && mt->total_frames > 0) {
                    if (produce) {
                        int64_t mp = hd_music_pos;
                        if (mp >= mt->total_frames) {
                            if (c->loop) {
                                hd_music_pos = mt->loop_start_frame;
                                mp = mt->loop_start_frame;
                            } else {
                                hd_music_active = 0;
                            }
                        }
                        if (hd_music_active && mp < mt->total_frames) {
                            float sm_l = mt->samples[mp * 2] * (1.0f / 32768.0f);
                            float sm_r = mt->samples[mp * 2 + 1] * (1.0f / 32768.0f);
                            float g = sq(c->dvol) * (c->dshift == 3 ? 0.25f : 1.0f);
                            ml_music += sm_l * g;
                            mr_music += sm_r * g;
                            hd_music_pos++;
                        }
                    } else {
                        /* nobody listens: keep the position moving, so the track is in step when output starts */
                        hd_music_pos++;
                        if (hd_music_pos >= mt->total_frames) {
                            if (c->loop)
                                hd_music_pos = mt->loop_start_frame;
                            else
                                hd_music_active = 0;
                        }
                    }
                    c->pos += c->step;
                    continue;
                }
            }
            float v = 0;
            if (c->type == T_PCM) {
                int64_t ip = (int64_t)c->pos;
                if (ip >= c->total) {
                    if (c->loop && c->loop_len > 0) {
                        c->pos -= (double)c->loop_len;
                        ip = (int64_t)c->pos;
                        if (ip < c->loop_start) {
                            c->pos = (double)c->loop_start;
                            ip = c->loop_start;
                        }
                        if (c->format == 2) {
                            c->pred = c->lpred;
                            c->index = c->lindex;
                            c->dec_pos = c->loop_start;
                        }
                    } else {
                        chan_stop(c);
                        continue;
                    }
                }
                if (c->hd) {
                    if (produce)
                        v = hd_sample(c, c->pos);
                } else if (c->direct && c->format != 2) {
                    if (produce) {
                        float q = stream_sample(c, c->pos);
                        if (opt_denoise > 0) {
                            if (!c->dn_on) {
                                if (!dn_pool[i])
                                    dn_pool[i] = (Dn *)malloc(sizeof(Dn));
                                dn_init(dn_pool[i], opt_denoise, c->sbr_src, RATE);
                                c->dn_on = 1;
                            }
                            q = dn_run(dn_pool[i], q);
                        }
                        v = sbr_run(&c->sbr, q);
                    }
                } else {
                    float q = sample_at(c, ip) / 32768.0f;
                    if (produce)
                        v = q;
                }
                c->pos += c->step;
            } else if (c->type == T_PSG) {
                double ph = fmod(c->pos, 8.0);
                v = ph < (c->duty + 1) ? 0.6f : -0.6f;
                c->pos += c->step;
            } else {
                c->pos += c->step;
                while (c->pos >= 1.0) {
                    c->pos -= 1.0;
                    uint32_t b = c->noise_lfsr & 1;
                    c->noise_lfsr >>= 1;
                    if (b)
                        c->noise_lfsr ^= 0x6000;
                }
                v = (c->noise_lfsr & 1) ? -0.5f : 0.5f;
            }
            if (!produce)
                continue;
            c->sgl += (tl[i] - c->sgl) * coef;
            c->sgr += (tr[i] - c->sgr) * coef;
            l += v * c->sgl;
            r += v * c->sgr;
        }
        if (produce) {
            l += ml_music;
            r += mr_music;
            bus_run(&l, &r);
            float mv = sq(master_vol) * 0.5f * user_volume;
            l = soft_limit(l * mv);
            r = soft_limit(r * mv);
            out[s * 2] = (int16_t)(l * 32000);
            out[s * 2 + 1] = (int16_t)(r * 32000);
        }
    }
}

/* ---- mixer ---- */
static void mix(int16_t *out, int n, int produce) {
    if (remaster > 0) {
        mix_hd(out, n, produce);
        return;
    }
    for (int s = 0; s < n; s++) {
        float l = 0, r = 0;
        for (int i = 0; i < NCH; i++) {
            Chan *c = &ch[i];
            if (!c->active)
                continue;
            static int nodirect = -1;
            if (nodirect < 0)
                nodirect = pc_env->nodirect != 0; /* debug: mute the streamed channel to hear/measure the sequenced sound only */
            if (nodirect && c->direct) {
                c->pos += c->step;
                continue;
            }
            float v = 0;
            if (c->type == T_PCM) {
                int64_t ip = (int64_t)c->pos;
                if (ip >= c->total) {
                    if (c->loop && c->loop_len > 0) {
                        c->pos -= (double)c->loop_len;
                        ip = (int64_t)c->pos;
                        if (ip < c->loop_start) {
                            c->pos = (double)c->loop_start;
                            ip = c->loop_start;
                        }
                        if (c->format == 2) {
                            c->pred = c->lpred;
                            c->index = c->lindex;
                            c->dec_pos = c->loop_start;
                        }
                    } else {
                        chan_stop(c);
                        continue;
                    }
                }
                if (produce)
                    v = sample_at(c, ip) / 32768.0f;
                else
                    sample_at(c, ip);
                {
                    static FILE *sd;
                    static int sdi;
                    if (!sdi) {
                        sdi = 1;
                        if (pc_env->streamdump)
                            sd = fopen(pc_env->streamdump, "wb");
                    }
                    if (sd && c->direct && (int64_t)(c->pos + c->step) != ip) {
                        int16_t q = (int16_t)(v * 32768.0f);
                        fwrite(&q, 2, 1, sd);
                    }
                } /* PC_STREAMDUMP=file: the samples the direct channel plays, at its own rate */
                c->pos += c->step;
            } else if (c->type == T_PSG) {
                double ph = fmod(c->pos, 8.0);
                v = ph < (c->duty + 1) ? 0.6f : -0.6f;
                c->pos += c->step;
            } else {
                c->pos += c->step;
                while (c->pos >= 1.0) {
                    c->pos -= 1.0;
                    uint32_t b = c->noise_lfsr & 1;
                    c->noise_lfsr >>= 1;
                    if (b)
                        c->noise_lfsr ^= 0x6000;
                    else {}
                }
                v = (c->noise_lfsr & 1) ? -0.5f : 0.5f;
            }
            if (!produce)
                continue;
            float g, gl, gr;
            if (c->direct) {
                g = sq(c->dvol) * (c->dshift == 3 ? 0.25f / 1 : 1.0f);
                gl = (127 - c->dpan) / 127.0f;
                gr = c->dpan / 127.0f;
                g *= 1.0f;
            } else {
                g = c->gain_track * ampl_gain(c->ampl);
                float a = c->dpan / 127.0f * 1.5707963f;
                gl = (float)cos(a);
                gr = (float)sin(a);
            }
            l += v * g * gl;
            r += v * g * gr;
        }
        if (produce) {
            float mv = sq(master_vol) * 0.5f * user_volume;
            l *= mv;
            r *= mv;
            l = l > 1 ? 1 : l < -1 ? -1 : l;
            r = r > 1 ? 1 : r < -1 ? -1 : r;
            out[s * 2] = (int16_t)(l * 32000);
            out[s * 2 + 1] = (int16_t)(r * 32000);
        }
    }
}

static void shared_update(void) {
    if (!shared_ptr)
        return;
    uint32_t status = 0, cs = 0;
    for (int i = 0; i < NPLAYER; i++)
        if (pl[i].active)
            status |= 1u << i;
    for (int i = 0; i < NCH; i++)
        if (ch[i].active)
            cs |= 1u << i;
    rt_wr32(shared_ptr + 4, status);
    rt_wr32(shared_ptr + 8, cs);
    for (int i = 0; i < NPLAYER; i++) {
        uint32_t b = shared_ptr + 0x20 + 36 * i;
        for (int v = 0; v < 16; v++)
            rt_wr16(b + v * 2, (uint16_t)pl[i].var[v]);
        rt_wr32(b + 32, pl[i].tick);
    }
    for (int v = 0; v < 16; v++)
        rt_wr16(shared_ptr + 0x20 + 36 * 16 + v * 2, (uint16_t)gvar[v]);
}

/* ---- audio device side ---- */
/* The mixer is driven by emulated time: the clock thread calls pc_snd_quarter() four times per frame, so the sample position of every
   channel (in particular the streamed music ring buffer) is exactly in step with the moments at which the game refills it from its
   alarms. The mixed samples go into a ring buffer that the SDL callback drains with a pre-roll cushion; pulling samples straight from the
   device clock instead made the stream's play position run ahead of the game's refills and replay stale data (crackling). */
#define RING 65536
#define PREROLL preroll
static int16_t ring[RING * 2];
static unsigned r_wr, r_rd;
static int primed;
static pthread_mutex_t rmtx = PTHREAD_MUTEX_INITIALIZER;
static unsigned underruns, drops;

static void ring_push(const int16_t *s, int n) {
    pthread_mutex_lock(&rmtx);
    for (int i = 0; i < n; i++) {
        if (r_wr - r_rd >= RING) {
            r_rd++;
            drops++;
        }
        ring[(r_wr % RING) * 2] = s[i * 2];
        ring[(r_wr % RING) * 2 + 1] = s[i * 2 + 1];
        r_wr++;
    }
    pthread_mutex_unlock(&rmtx);
}

static void produce(int n) { /* n sample frames of engine time; caller holds LOCK */
    static int16_t buf[1024 * 2];
    static FILE *pcm;
    static int pcm_init;
    if (!pcm_init) {
        pcm_init = 1;
        if (pc_env->pcm)
            pcm = fopen(pc_env->pcm, "wb");
    } /* PC_PCM=file: the mix as raw s16 stereo 32768 Hz */
    int done = 0;
    while (done < n) {
        int k = (int)(SAMPLES_PER_TICK - tick_acc + 0.999);
        if (k < 1)
            k = 1;
        if (k > n - done)
            k = n - done;
        if (tick_acc + k >= SAMPLES_PER_TICK) {
            for (int i = 0; i < NPLAYER; i++)
                player_tick(i);
            channels_update();
        }
        int produce_audio = pcm != 0 || audio_open;
        mix(buf, k, produce_audio);
        if (produce_audio) {
            if (audio_open)
                ring_push(buf, k);
            if (pcm) {
                fwrite(buf, 4, k, pcm);
                fflush(pcm);
            }
        }
        tick_acc += k;
        if (tick_acc >= SAMPLES_PER_TICK)
            tick_acc -= SAMPLES_PER_TICK;
        done += k;
    }
}

void pc_snd_quarter(void) {
    snd_init();
    static double acc;
    acc += (double)RATE * 560190.0 / 33513982.0 / 4.0;
    int n = (int)acc;
    acc -= n;
    if (audio_open && primed) {
        pthread_mutex_lock(&rmtx);
        unsigned avail = r_wr - r_rd;
        pthread_mutex_unlock(&rmtx);
        if (avail < 8192)
            n += (avail < 4096 ? 2 : 1);
        else if (avail > 10240 && n > 1)
            n--;
    }
    LOCK();
    shared_ptr = rd32(0x02137d20);
    {
        static int cnt;
        if (pc_env->trace_mix && ++cnt % 480 == 0) {
            fprintf(stderr, "[mix] f%u:", pc_frame);
            for (int i = 0; i < NCH; i++)
                if (ch[i].active)
                    fprintf(stderr, " ch%d[%04x %04x vol %d](t%d d%d env%d ampl %d key %d step %.3f pos %.0f/%lld fmt %d)", i,
                            rd16(ch[i].data + 400), rd16(ch[i].data + 1000), ch[i].dvol, ch[i].type, ch[i].direct, ch[i].env, ch[i].ampl,
                            ch[i].key, ch[i].step, ch[i].pos, (long long)ch[i].total, ch[i].format);
            fputc('\n', stderr);
        }
    }
    produce(n);
    shared_update();
    UNLOCK();
}
void pc_snd_frame(void) {
    if (pc_det_period)
        for (int q = 0; q < 4; q++)
            pc_snd_quarter();
} /* deterministic mode has no clock thread */

void pc_snd_audio(int16_t *out, int frames) { /* SDL callback: drains the ring buffer */
    static int trace = -1;
    static unsigned calls;
    if (trace < 0)
        trace = pc_env->trace_audio != 0;
    pthread_mutex_lock(&rmtx);
    unsigned avail = r_wr - r_rd;
    if (!primed && avail >= (unsigned)PREROLL)
        primed = 1;
    if (primed && avail > 32768u) {
        r_rd = r_wr - 10240;
        drops++;
        avail = r_wr - r_rd;
    } /* device clock slower than ours: shed latency */
    int take = primed ? (int)(avail < (unsigned)frames ? avail : (unsigned)frames) : 0;
    for (int i = 0; i < take; i++) {
        out[i * 2] = ring[(r_rd % RING) * 2];
        out[i * 2 + 1] = ring[(r_rd % RING) * 2 + 1];
        r_rd++;
    }
    static int was_underrun = 0;
    if (was_underrun && take > 0) {
        int ramp = take < 32 ? take : 32;
        for (int i = 0; i < ramp; i++) {
            float f = (float)(i + 1) / (float)ramp;
            out[i * 2] = (int16_t)(out[i * 2] * f);
            out[i * 2 + 1] = (int16_t)(out[i * 2 + 1] * f);
        }
        was_underrun = 0;
    }
    if (take < frames) {
        if (primed) {
            underruns++;
            was_underrun = 1;
        }
        int ramp = frames - take;
        if (ramp > 32)
            ramp = 32;
        int16_t last_l = take > 0 ? out[(take - 1) * 2] : 0;
        int16_t last_r = take > 0 ? out[(take - 1) * 2 + 1] : 0;
        for (int i = 0; i < ramp; i++) {
            float f = 1.0f - (float)(i + 1) / (float)ramp;
            out[(take + i) * 2] = (int16_t)(last_l * f);
            out[(take + i) * 2 + 1] = (int16_t)(last_r * f);
        }
        if (take + ramp < frames)
            memset(out + (take + ramp) * 2, 0, (size_t)(frames - take - ramp) * 4);
    }
    unsigned level = r_wr - r_rd;
    pthread_mutex_unlock(&rmtx);
    if (trace && ++calls % 160 == 0)
        fprintf(stderr, "[audio] %u callbacks: ring level %u frames, underruns %u, drops %u\n", calls, level, underruns, drops);
}
void pc_snd_set_audio(int open) {
    audio_open = open;
}

/* ---- commands (snd_command.c: SND_CommandProc) ---- */
static void player_param(int pi, uint32_t off, uint32_t val, int size) {
    Player *p = &pl[pi & 15];
    (void)size;
    switch (off) {
        case 4: p->prio = val & 255; break;
        case 5: p->volume = val & 255; break;
        case 6: p->extfader = (int16_t)val; break;
        case 0x18: p->tempo = (uint16_t)val; break;
        case 0x1a: p->ratio = (uint16_t)val; break;
        default: break;
    }
}
static void track_param(int pi, uint32_t mask, uint32_t off, uint32_t val, int size) {
    Player *p = &pl[pi & 15];
    (void)size;
    for (int i = 0; i < NTRACK; i++) {
        if (!(mask & (1u << i)))
            continue;
        Track *t = &p->tr[i];
        switch (off) {
            case 4: t->volume = val & 255; break;
            case 5: t->volume2 = val & 255; break;
            case 6: t->pitch_bend = (int8_t)val; break;
            case 7: t->bend_range = val & 255; break;
            case 8: t->pan = (int8_t)val; break;
            case 9: t->ext_pan = (int8_t)val; break;
            case 10: t->extfader = (int16_t)val; break;
            case 12: t->ext_pitch = (int16_t)val; break;
            case 14: t->attack = val & 255; break;
            case 15: t->decay = val & 255; break;
            case 16: t->sustain = val & 255; break;
            case 17: t->release = val & 255; break;
            case 18: t->prio = val & 255; break;
            case 19: t->transpose = (int8_t)val; break;
            default: break;
        }
    }
}

void pc_snd_command(uint32_t id, const uint32_t a[4]) {
    snd_init();
    LOCK();
    switch (id) {
        case 0:
            prepare_seq(a[0] & 15, a[1], a[2], a[3]);
            pl[a[0] & 15].active = 1;
            pl[a[0] & 15].prepared = 0;
            break; /* START_SEQ */
        case 1: stop_player(a[0] & 15); break;
        case 2: prepare_seq(a[0] & 15, a[1], a[2], a[3]); break;
        case 3: {
            Player *p = &pl[a[0] & 15];
            if (p->prepared) {
                p->active = 1;
                p->prepared = 0;
            }
            break;
        }
        case 4: pl[a[0] & 15].pause = a[1] != 0; break;
        case 5: break; /* SKIP_SEQ */
        case 6: player_param((int)a[0], a[1], a[2], (int)a[3]); break;
        case 7: track_param((int)(a[0] & 0xffffff), a[1], a[2], a[3], (int)(a[0] >> 24)); break;
        case 8: {
            Player *p = &pl[a[0] & 15];
            for (int i = 0; i < NTRACK; i++)
                if (a[1] & (1u << i)) {
                    p->tr[i].mute = a[2] != 0;
                    if (a[2] >= 2)
                        release_channels(a[0] & 15, i);
                }
            break;
        }
        case 9: {
            Player *p = &pl[a[0] & 15];
            for (int i = 0; i < NTRACK; i++)
                if (a[1] & (1u << i))
                    p->tr[i].chmask = a[2];
            break;
        }
        case 10: pl[a[0] & 15].var[a[1] & 15] = (int16_t)a[2]; break;
        case 11: gvar[a[0] & 15] = (int16_t)a[1]; break;
        case 12:
            for (int i = 0; i < NCH; i++)
                if ((a[0] & (1u << i)) && ch[i].direct) {
                    ch[i].active = 1;
                    ch[i].pos = 0;
                    ch[i].dec_pos = 0;
                    if (i == MUSIC_CHANNEL && remaster > 0 && pending_master_track >= 0) {
                        load_master_track(&master_tracks[pending_master_track]);
                        active_master_track = pending_master_track;
                        hd_music_pos = 0;
                        hd_music_active = 1;
                    }
                }
            break; /* START_TIMER */
        case 13:
            for (int i = 0; i < NCH; i++)
                if (a[0] & (1u << i)) {
                    if (ch[i].direct)
                        chan_stop(&ch[i]);
                    if (i == MUSIC_CHANNEL) {
                        hd_music_active = 0;
                    }
                }
            break;
        case 14: { /* SETUP_CHANNEL_PCM */
            int cn = a[0] & 15;
            Chan *c = &ch[cn];
            int lock = c->locked;
            memset(c, 0, sizeof *c);
            c->locked = lock;
            c->direct = 1;
            c->type = T_PCM;
            c->format = (a[3] >> 24) & 3;
            c->loop = ((a[3] >> 26) & 3) != 2;
            int loop_start = a[3] & 0xffff, loop_len = a[2] & 0x3fffff;
            c->dpan = (a[3] >> 16) & 127;
            c->dvol = (a[2] >> 24) & 127;
            c->dshift = (a[2] >> 22) & 3;
            c->dtimer = (a[0] >> 16) & 0xffff;
            c->data = a[1] & 0x7ffffff;
            if (c->format == 0) {
                c->loop_start = loop_start * 4;
                c->loop_len = loop_len * 4;
                c->total = c->loop_start + c->loop_len;
            } else if (c->format == 1) {
                c->loop_start = loop_start * 2;
                c->loop_len = loop_len * 2;
                c->total = c->loop_start + c->loop_len;
            } else {
                c->pred = (int16_t)rd16(c->data);
                c->index = rd16(c->data + 2) & 127;
                if (c->index > 88)
                    c->index = 88;
                c->data += 4;
                c->lpred = c->pred;
                c->lindex = c->index;
                c->loop_start = ((int64_t)loop_start - 1) * 8;
                if (c->loop_start < 0)
                    c->loop_start = 0;
                c->loop_len = loop_len * 8;
                c->total = c->loop_start + c->loop_len;
            }
            c->step = c->dtimer ? (16756991.0 / c->dtimer) / RATE : 1.0;
            c->prio = 255;
            if (cn == MUSIC_CHANNEL && remaster > 0 && pending_master_track >= 0) {
                load_master_track(&master_tracks[pending_master_track]);
                active_master_track = pending_master_track;
                hd_music_pos = 0;
                hd_music_active = 1;
            }
            if (pc_env->trace_notes) {
                fprintf(stderr, "[chan%d] direct fmt %d loop %d start %lld len %lld vol %d shift %d pan %d timer %d data:", cn, c->format,
                        c->loop, (long long)c->loop_start, (long long)c->loop_len, c->dvol, c->dshift, c->dpan, c->dtimer);
                for (int k = 0; k < 16; k++)
                    fprintf(stderr, " %04x", rd16(c->data + k * 2));
                fprintf(stderr, "\n");
            }
            break;
        }
        case 19:
            for (int i = 0; i < NCH; i++)
                if ((a[0] & (1u << i)) && ch[i].direct) {
                    ch[i].dtimer = (int)a[1];
                    ch[i].step = (16756991.0 / ch[i].dtimer) / RATE;
                }
            break;
        case 20:
            for (int i = 0; i < NCH; i++)
                if ((a[0] & (1u << i)) && ch[i].direct) {
                    ch[i].dvol = (int)a[1];
                    ch[i].dshift = (int)a[2];
                }
            break;
        case 21:
            for (int i = 0; i < NCH; i++)
                if ((a[0] & (1u << i)) && ch[i].direct)
                    ch[i].dpan = (int)a[1];
            break;
        case 23: master_vol = (int)a[0] & 127; break;
        case 26:
            for (int i = 0; i < NCH; i++)
                if (a[0] & (1u << i))
                    ch[i].locked = 1;
            break;
        case 27:
            for (int i = 0; i < NCH; i++)
                if (a[0] & (1u << i))
                    ch[i].locked = 0;
            break;
        case 28:
            for (int i = 0; i < NCH; i++)
                if ((a[0] & (1u << i)) && !ch[i].locked) {
                    chan_stop(&ch[i]);
                    if (i == MUSIC_CHANNEL) {
                        hd_music_active = 0;
                    }
                }
            break;
        case 29: shared_ptr = a[0]; break;
        default: break;
    }
    shared_update();
    UNLOCK();
}

/* PC_FAKEAUDIO=1 (headless tests): a host thread plays the role of the SDL audio device, pulling 10 ms blocks in real time and
   appending them to PC_PCM_DEV, so the real-time code path (audio thread vs game thread) can be tested without sound hardware */
static void *fake_dev(void *arg) {
    (void)arg;
    FILE *f = pc_env->pcm_dev ? fopen(pc_env->pcm_dev, "wb") : 0;
    static int16_t buf[2048 * 2];
    LARGE_INTEGER fq, t0, now;
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&t0);
    long long done = 0;
    for (;;) {
        QueryPerformanceCounter(&now);
        long long want = (now.QuadPart - t0.QuadPart) * RATE / fq.QuadPart;
        if (want - done < 328) {
            Sleep(2);
            continue;
        }
        int n = (int)(want - done);
        if (n > 2048)
            n = 2048;
        pc_snd_audio(buf, n);
        done += n;
        if (f) {
            fwrite(buf, 4, n, f);
            fflush(f);
        }
    }
    return 0;
}
void pc_snd_start_fake_device(void) {
    pthread_t th;
    audio_open = 1;
    pthread_create(&th, 0, fake_dev, 0);
}

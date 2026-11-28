/* Run-time side of the texture remaster: finds the HD version of a DS texture (built by texremaster.c) and samples it with trilinear
   filtering. The lookup key is the CRC of the texel bytes plus the palette contents, so it works wherever the game puts the texture
   in VRAM. Two packs are read: data/textures_hd/tex.pack.hd (neural, from the Python bake tools; preferred) and tex.hd (made by the
   extraction step). See remaster.h for their layout. */
#include "pc.h"
#include "remaster.h"
#include "dsp.h"
#include "texhd.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t crc, off;
    uint16_t w, h;
    uint8_t fmt, S, flags, pad;
    uint16_t pal_len;
    uint8_t pal[512];
} TEnt;

/* the entries of both packs, the neural one first: where both know a texture it wins */
static FILE *files[2];
static TEnt *ents;
static uint8_t *src; /* which file an entry's pixels are in */
static int nents;
static HdTex **loaded;
static int *by_crc; /* entry indices sorted by crc, then by file */

static int cmp_crc(const void *a, const void *b) {
    int i = *(const int *)a, j = *(const int *)b;
    uint32_t x = ents[i].crc, y = ents[j].crc;
    return x != y ? (x < y ? -1 : 1) : src[i] - src[j];
}

static void add_pack(const char *path, int slot) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    uint32_t hdr[4];
    if (fread(hdr, 4, 4, f) != 4 || hdr[0] != TEX_MAGIC || hdr[1] != 1 || hdr[2] == 0 || hdr[2] > 100000) {
        fclose(f);
        return;
    }
    int n = (int)hdr[2];
    TEnt *e = (TEnt *)realloc(ents, (size_t)(nents + n) * sizeof(TEnt));
    uint8_t *s = (uint8_t *)realloc(src, (size_t)(nents + n));
    ents = e ? e : ents;
    src = s ? s : src;
    if (!e || !s || fread(ents + nents, sizeof(TEnt), (size_t)n, f) != (size_t)n) {
        fclose(f);
        return;
    }
    memset(src + nents, slot, (size_t)n);
    files[slot] = f;
    nents += n;
    fprintf(stderr, "[texhd] Loaded %d textures from %s\n", n, path);
}

int pc_texhd_init(const char *game_dir) {
    static const char *names[2] = {"tex.pack.hd", "tex.hd"}; /* Python bake tools; extraction step (texremaster.c) */
    for (int i = 0; i < 2; i++) {
        char path[600];
        snprintf(path, sizeof path, "%s/data/textures_hd/%s", game_dir, names[i]);
        add_pack(path, i);
    }
    if (!nents)
        return 0;
    loaded = (HdTex **)calloc((size_t)nents, sizeof(HdTex *));
    by_crc = (int *)malloc((size_t)nents * sizeof(int));
    for (int i = 0; i < nents; i++)
        by_crc[i] = i;
    qsort(by_crc, (size_t)nents, sizeof(int), cmp_crc);
    return 1;
}

static HdTex *load(int e) {
    const TEnt *te = &ents[e];
    int W = te->w * te->S, H = te->h * te->S, ch = te->flags & 1 ? 4 : 3;
    uint8_t *raw = (uint8_t *)malloc((size_t)W * H * ch);
    FILE *file = files[src[e]];
    fseek(file, (long)te->off, SEEK_SET);
    if (!raw || fread(raw, 1, (size_t)W * H * ch, file) != (size_t)W * H * ch) {
        free(raw);
        return 0;
    }
    HdTex *t = (HdTex *)calloc(1, sizeof *t);
    t->w = te->w;
    t->h = te->h;
    t->S = te->S;
    t->alpha = te->flags & 1;
    t->crc = te->crc;
    t->lw[0] = W;
    t->lh[0] = H;
    t->lv[0] = (uint8_t *)malloc((size_t)W * H * 4);
    for (int i = 0; i < W * H; i++) {
        t->lv[0][i * 4] = raw[i * ch];
        t->lv[0][i * 4 + 1] = raw[i * ch + 1];
        t->lv[0][i * 4 + 2] = raw[i * ch + 2];
        t->lv[0][i * 4 + 3] = ch == 4 ? raw[i * ch + 3] : 255;
    }
    free(raw);
    t->nlev = 1;
    while (t->nlev < 8 && t->lw[t->nlev - 1] > 1 && t->lh[t->nlev - 1] > 1) { /* box-filtered mip chain (alpha-weighted colour) */
        int l = t->nlev, pw = t->lw[l - 1], ph = t->lh[l - 1], w = pw / 2, h = ph / 2;
        t->lw[l] = w;
        t->lh[l] = h;
        t->lv[l] = (uint8_t *)malloc((size_t)w * h * 4);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                float s[3] = {0, 0, 0}, a = 0;
                for (int k = 0; k < 4; k++) {
                    const uint8_t *p = t->lv[l - 1] + (((y * 2 + (k >> 1)) * pw) + x * 2 + (k & 1)) * 4;
                    float pa = p[3] / 255.0f;
                    for (int c = 0; c < 3; c++)
                        s[c] += p[c] * pa;
                    a += pa;
                }
                uint8_t *q = t->lv[l] + (y * w + x) * 4;
                for (int c = 0; c < 3; c++)
                    q[c] = (uint8_t)(a > 0 ? s[c] / a + 0.5f : 0);
                q[3] = (uint8_t)(a * 255 / 4 + 0.5f);
            }
        t->nlev++;
    }
    return t;
}

const HdTex *pc_texhd_find(uint32_t crc, int fmt, int w, int h, const uint8_t *pal, int pal_avail, int opaque) {
    if (!nents)
        return 0;
    int lo = 0, hi = nents - 1, first = -1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        uint32_t c = ents[by_crc[m]].crc;
        if (c < crc)
            lo = m + 1;
        else if (c > crc)
            hi = m - 1;
        else {
            first = m;
            hi = m - 1;
        }
    }
    if (first < 0)
        return 0;
    for (int m = first; m < nents && ents[by_crc[m]].crc == crc; m++) {
        int e = by_crc[m];
        const TEnt *te = &ents[e];
        if (te->fmt != fmt || te->w != w || te->h != h || te->pal_len > pal_avail || memcmp(te->pal, pal, te->pal_len))
            continue;
        if (opaque && (te->flags & 1))
            continue;
        if (!loaded[e]) {
            static int nhits = 0;
            if (nhits++ < 5)
                fprintf(stderr, "[texhd] Loaded 3D HD texture %08x (%dx%d -> %dx%d)\n", crc, te->w, te->h, te->w * te->S, te->h * te->S);
            loaded[e] = load(e);
        }
        return loaded[e];
    }
    return 0;
}

static inline int wrapc(int i, int n, int rep, int flip) { /* n is a power of two */
    if (rep) {
        if (flip) {
            int m = i & (2 * n - 1);
            return m >= n ? 2 * n - 1 - m : m;
        }
        return i & (n - 1);
    }
    return i < 0 ? 0 : i >= n ? n - 1 : i;
}

static void bilinear(const HdTex *t, int l, float u, float v, int wf, float *o) { /* o: premultiplied r, g, b (0..255), a (0..1) */
    int W = t->lw[l], H = t->lh[l];
    float x = u * W / t->w - 0.5f, y = v * H / t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    int rs = wf & 1, rt = (wf >> 1) & 1, fs = (wf >> 2) & 1, ft = (wf >> 3) & 1;
    int xa = wrapc(x0, W, rs, fs), xb = wrapc(x0 + 1, W, rs, fs), ya = wrapc(y0, H, rt, ft), yb = wrapc(y0 + 1, H, rt, ft);
    const uint8_t *p00 = t->lv[l] + (ya * W + xa) * 4, *p10 = t->lv[l] + (ya * W + xb) * 4, *p01 = t->lv[l] + (yb * W + xa) * 4,
                  *p11 = t->lv[l] + (yb * W + xb) * 4;
    float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
    float a = (p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11) * (1.0f / 255);
    float a00 = p00[3] * w00, a10 = p10[3] * w10, a01 = p01[3] * w01, a11 = p11[3] * w11;
    for (int c = 0; c < 3; c++)
        o[c] = (p00[c] * a00 + p10[c] * a10 + p01[c] * a01 + p11[c] * a11) * (1.0f / 255);
    o[3] = a;
}

/* u, v in native texel units; lod in HD texels per screen pixel (log2). Output is straight colour 0..255 and alpha 0..1. */
void pc_texhd_sample(const HdTex *t, float u, float v, float lod, int wf, float *out) {
    float a[4], b[4];
    if (lod < 0)
        lod = 0;
    if (lod > t->nlev - 1)
        lod = (float)(t->nlev - 1);
    int l = (int)lod;
    float f = lod - l;
    bilinear(t, l, u, v, wf, a);
    if (f > 0.2f && f < 0.8f && l + 1 < t->nlev) {
        bilinear(t, l + 1, u, v, wf, b);
        for (int c = 0; c < 4; c++)
            a[c] += (b[c] - a[c]) * f;
    }
    if (a[3] > 1e-4f) {
        float inv = 1.0f / a[3];
        out[0] = a[0] * inv;
        out[1] = a[1] * inv;
        out[2] = a[2] * inv;
    } else
        out[0] = out[1] = out[2] = 0;
    out[3] = a[3];
}

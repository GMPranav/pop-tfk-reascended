/* Texture remaster step. Every 3D texture of the game (3d/texture/.../<name> = TXET descriptor -> <name>_ttexel + palette) is decoded
   exactly like the DS does and rebuilt at 2x-4x its size with purely algorithmic methods (no learned models):
     1. colour bleeding under transparent texels, so no dark fringes appear when the result is filtered,
     2. two edge-preserving bilateral filters that remove the palette dithering / quantisation noise,
     3. Lanczos-3 upsampling,
     4. six rounds of iterative back-projection: the upsampled image is corrected until its box-filtered reduction equals the (cleaned)
        original, which restores edge sharpness that plain interpolation loses,
     5. edge-directed smoothing: along every straight edge (structure tensor) the staircase of the 1-texel art is smoothed out, the
        profile across the edge is left alone,
     6. a sharpening mask clamped to the local range, so no ringing appears,
     7. cut-out alpha (1-bit masks) is rebuilt as a smooth, anti-aliased edge (smoothed along its edges too).
   Textures that tile are filtered across their seams. Result: <game>/data/textures_hd/tex.hd, which texhd.c looks up at run time by the
   CRC of the texel bytes and the palette contents. The extracted originals are never modified. */
#include "remaster.h"
#include "pc_util.h"
#include "dsp.h"
#include "imgproc.h"
#include "texneural.h"
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>

/* ---- file list ---- */
typedef struct {
    char (*p)[512];
    int n, cap;
} List;
static void walk(const char *dir, List *l) {
    char pat[600];
    snprintf(pat, sizeof pat, "%s/*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (fd.cFileName[0] == '.')
            continue;
        char full[600];
        snprintf(full, sizeof full, "%s/%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            walk(full, l);
        else {
            size_t n = strlen(fd.cFileName);
            if ((n > 7 && !strcmp(fd.cFileName + n - 7, "_ttexel")) || (n > 6 && !strcmp(fd.cFileName + n - 6, "_texel")))
                continue;
            if (strlen(full) >= 512)
                continue;
            if (l->n == l->cap) {
                l->cap = l->cap ? l->cap * 2 : 256;
                l->p = (char (*)[512])realloc(l->p, (size_t)l->cap * 512);
            }
            strcpy(l->p[l->n++], full);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

/* ---- decoding: rgb 0..255 straight colour, alpha 0..1 ---- */
typedef struct {
    int w, h;
    float *c;
    float *a;
} Img; /* c: w*h*3, a: w*h */

static int pal_entries(int fmt) {
    return fmt == 2 ? 4 : fmt == 3 ? 16 : fmt == 4 ? 256 : fmt == 1 ? 32 : fmt == 6 ? 8 : 0;
}
static int bits_per_texel(int fmt) {
    return fmt == 2 ? 2 : fmt == 3 ? 4 : (fmt == 1 || fmt == 4 || fmt == 6) ? 8 : 0;
}

static void decode(int fmt, int w, int h, const uint8_t *raw, const uint8_t *pal, int npal, Img *o) {
    o->w = w;
    o->h = h;
    o->c = (float *)malloc((size_t)w * h * 3 * sizeof(float));
    o->a = (float *)malloc((size_t)w * h * sizeof(float));
    for (int i = 0; i < w * h; i++) {
        int idx, alpha = 1;
        float a = 1.0f;
        switch (fmt) {
            case 1: {
                uint8_t b = raw[i];
                idx = b & 31;
                a = (b >> 5) / 7.0f;
                break;
            }
            case 6: {
                uint8_t b = raw[i];
                idx = b & 7;
                a = (b >> 3) / 31.0f;
                break;
            }
            case 2:
                idx = (raw[i >> 2] >> ((i & 3) * 2)) & 3;
                alpha = idx != 0;
                a = (float)alpha;
                break;
            case 3:
                idx = (i & 1) ? raw[i >> 1] >> 4 : raw[i >> 1] & 15;
                alpha = idx != 0;
                a = (float)alpha;
                break;
            default:
                idx = raw[i];
                alpha = idx != 0;
                a = (float)alpha;
                break;
        }
        uint32_t c = idx < npal ? (uint32_t)(pal[idx * 2] | (pal[idx * 2 + 1] << 8)) : 0;
        o->c[i * 3] = (float)((c & 31) * 255) / 31;
        o->c[i * 3 + 1] = (float)(((c >> 5) & 31) * 255) / 31;
        o->c[i * 3 + 2] = (float)(((c >> 10) & 31) * 255) / 31;
        o->a[i] = a;
    }
}

static void bleed(Img *im, int periodic) { /* give transparent texels the colour of their opaque neighbours */
    int w = im->w, h = im->h;
    char *done = (char *)malloc((size_t)w * h);
    for (int i = 0; i < w * h; i++)
        done[i] = im->a[i] > 0.02f;
    for (int pass = 0; pass < 8; pass++) {
        char *nd = (char *)malloc((size_t)w * h);
        memcpy(nd, done, (size_t)w * h);
        int any = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                if (done[y * w + x])
                    continue;
                float s[3] = {0, 0, 0};
                int n = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int j = pc_wrapi(y + dy, h, periodic) * w + pc_wrapi(x + dx, w, periodic);
                        if (done[j]) {
                            for (int k = 0; k < 3; k++)
                                s[k] += im->c[j * 3 + k];
                            n++;
                        }
                    }
                if (n) {
                    for (int k = 0; k < 3; k++)
                        im->c[(y * w + x) * 3 + k] = s[k] / n;
                    nd[y * w + x] = 1;
                    any = 1;
                }
            }
        free(done);
        done = nd;
        if (!any)
            break;
    }
    free(done);
}

#define upsample img_upsample
#define bilateral img_bilateral
#define blur_planes img_blur_planes
#define dir_smooth img_dir_smooth

static int looks_periodic(const Img *im) { /* do opposite edges continue each other (a tiling texture)? */
    int w = im->w, h = im->h;
    double edge = 0, inner = 0;
    int n = 0;
    for (int y = 0; y < h; y++)
        for (int k = 0; k < 3; k++) {
            edge += fabs(im->c[(y * w) * 3 + k] - im->c[(y * w + w - 1) * 3 + k]);
            inner += fabs(im->c[(y * w + w / 2) * 3 + k] - im->c[(y * w + w / 2 - 1) * 3 + k]);
            n++;
        }
    for (int x = 0; x < w; x++)
        for (int k = 0; k < 3; k++) {
            edge += fabs(im->c[x * 3 + k] - im->c[((h - 1) * w + x) * 3 + k]);
            inner += fabs(im->c[((h / 2) * w + x) * 3 + k] - im->c[((h / 2 - 1) * w + x) * 3 + k]);
            n++;
        }
    (void)n;
    return edge < inner * 1.5 + 4 * (w + h);
}

/* unsharp mask whose result is clamped to the local range (no ringing) */
static void unsharp_clamped(float *img, int w, int h, int S, int periodic, float amount) {
    size_t n = (size_t)w * h * 3;
    float *bl = (float *)malloc(n * sizeof(float)), *lo = (float *)malloc(n * sizeof(float)), *hi = (float *)malloc(n * sizeof(float));
    blur_planes(img, bl, w, h, 3, S * 0.55f, periodic);
    int r = (S + 1) / 2;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) { /* box min / max */
                float mn = 1e9f, mx = -1e9f;
                for (int dy = -r; dy <= r; dy++)
                    for (int dx = -r; dx <= r; dx++) {
                        float v = img[(pc_wrapi(y + dy, h, periodic) * w + pc_wrapi(x + dx, w, periodic)) * 3 + c];
                        if (v < mn)
                            mn = v;
                        if (v > mx)
                            mx = v;
                    }
                lo[(y * w + x) * 3 + c] = mn;
                hi[(y * w + x) * 3 + c] = mx;
            }
    for (size_t i = 0; i < n; i++) {
        float v = img[i] + amount * (img[i] - bl[i]);
        img[i] = v < lo[i] ? lo[i] : v > hi[i] ? hi[i] : v;
    }
    free(bl);
    free(lo);
    free(hi);
}

/* the enhanced image: RGBA8, (w*S) x (h*S) */
static uint8_t *enhance(Img *im, int S, int cutout, int *has_alpha) {
    int w = im->w, h = im->h, W = w * S, H = h * S;
    int periodic = looks_periodic(im);
    float *den = (float *)malloc((size_t)w * h * 3 * sizeof(float)), *den2 = (float *)malloc((size_t)w * h * 3 * sizeof(float));
    bleed(im, periodic);
    bilateral(im->c, w, h, periodic, 20.0f, den2); /* two bilateral passes remove the palette dithering */
    bilateral(den2, w, h, periodic, 14.0f, den);
    free(den2);
    float *hr = upsample(den, w, h, 3, S, periodic);
    float *lo = (float *)malloc((size_t)w * h * 3 * sizeof(float));
    for (int it = 0; it < 6; it++) { /* iterative back-projection */
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                for (int k = 0; k < 3; k++) {
                    float s = 0;
                    for (int dy = 0; dy < S; dy++)
                        for (int dx = 0; dx < S; dx++)
                            s += hr[((y * S + dy) * W + x * S + dx) * 3 + k];
                    lo[(y * w + x) * 3 + k] = den[(y * w + x) * 3 + k] - s / (S * S);
                }
        float *corr = upsample(lo, w, h, 3, S, periodic);
        for (int i = 0; i < W * H * 3; i++)
            hr[i] += corr[i];
        free(corr);
    }
    for (int i = 0; i < W * H * 3; i++)
        hr[i] = hr[i] < 0 ? 0 : hr[i] > 255 ? 255 : hr[i];
    dir_smooth(hr, W, H, 3, 1.0f, S, periodic);
    unsharp_clamped(hr, W, H, S, periodic, 0.7f);
    float *ha = upsample(im->a, w, h, 1, S, periodic);
    for (int i = 0; i < W * H; i++)
        ha[i] = ha[i] < 0 ? 0 : ha[i] > 1 ? 1 : ha[i];
    if (cutout)
        dir_smooth(ha, W, H, 1, 255.0f, S, periodic); /* smooth the staircase of the 1-bit mask too */
    uint8_t *out = (uint8_t *)malloc((size_t)W * H * 4);
    int any = 0;
    for (int i = 0; i < W * H; i++) {
        float a = ha[i];
        if (cutout) {
            float t = (a - 0.3f) / 0.4f;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            a = t * t * (3 - 2 * t);
        } else
            a = a < 0 ? 0 : a > 1 ? 1 : a;
        for (int k = 0; k < 3; k++) {
            float v = hr[i * 3 + k];
            out[i * 4 + k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f);
        }
        out[i * 4 + 3] = (uint8_t)(a * 255 + 0.5f);
        if (out[i * 4 + 3] != 255)
            any = 1;
    }
    *has_alpha = any;
    free(den);
    free(hr);
    free(lo);
    free(ha);
    return out;
}

/* ---- main entry ---- */
typedef struct {
    uint32_t crc, off;
    uint16_t w, h;
    uint8_t fmt, S, flags, pad;
    uint16_t pal_len;
    uint8_t pal[512];
} TEnt; /* flags: 1 = alpha plane stored */

typedef struct {
    TEnt e;
    Img im;
    int cutout, has_alpha;
    uint8_t *px;
} Job;
typedef struct {
    Job *jobs;
    int n;
    volatile LONG next, done;
    void (*progress)(int, int);
} Pool;

static DWORD WINAPI worker(LPVOID arg) { /* the textures are independent: enhance them on all cores */
    Pool *pl = (Pool *)arg;
    for (;;) {
        int i = (int)InterlockedIncrement(&pl->next) - 1;
        if (i >= pl->n)
            break;
        Job *j = &pl->jobs[i];
        if (pc_texneural_available()) {
            bleed(&j->im, looks_periodic(&j->im));
            j->px = pc_texneural_enhance(j->im.c, j->im.a, j->im.w, j->im.h, j->e.S, looks_periodic(&j->im), j->cutout, &j->has_alpha);
            if (!j->px)
                j->px = enhance(&j->im, j->e.S, j->cutout, &j->has_alpha);
        } else {
            j->px = enhance(&j->im, j->e.S, j->cutout, &j->has_alpha);
        }
        free(j->im.c);
        free(j->im.a);
        j->im.c = 0;
        j->im.a = 0;
        LONG d = InterlockedIncrement(&pl->done);
        if (pl->progress)
            pl->progress((int)d, pl->n);
    }
    return 0;
}

int pc_remaster_textures(const char *game_dir, void (*progress)(int done, int total), char *err, size_t errsz) {
    char root[512], path[700];
    snprintf(root, sizeof root, "%s/data/files", game_dir);
    char mpath[700];
    snprintf(mpath, sizeof mpath, "%s/tfk_tex_model.bin", game_dir);
    if (!pc_texneural_available())
        pc_texneural_init(mpath); /* optional: without it the textures are enhanced by the built-in filters */
    List l = {0};
    snprintf(path, sizeof path, "%s/3d/texture", root);
    walk(path, &l);
    if (!l.n)
        PC_FAIL("no textures under %s", path);
    Job *jobs = (Job *)calloc((size_t)l.n, sizeof(Job));
    int nj = 0;
    for (int i = 0; i < l.n; i++) { /* pass 1: decode every distinct texture */
        size_t dn;
        uint8_t *d = pc_slurp(l.p[i], &dn);
        if (d && dn > 16 && !memcmp(d, "TXET", 4)) {
            uint32_t l1 = pc_le32(d + 4);
            size_t o = 8 + l1;
            if (o + 4 <= dn) {
                uint32_t l2 = pc_le32(d + o);
                if (8 + l1 <= dn && o + 4 + l2 <= dn && l1 < 400 && l2 < 400) {
                    char tp[512], pp[512];
                    memcpy(tp, d + 8, l1);
                    tp[l1] = 0;
                    memcpy(pp, d + o + 4, l2);
                    pp[l2] = 0;
                    char a[700], b[700];
                    snprintf(a, sizeof a, "%s/%s", root, tp);
                    snprintf(b, sizeof b, "%s/%s", root, pp);
                    size_t tn, pn;
                    uint8_t *t = pc_slurp(a, &tn), *p = pc_slurp(b, &pn);
                    if (t && p && tn > 16 && pn > 8 && !memcmp(t, "LXET", 4) && !memcmp(p, "TTLP", 4)) {
                        int fmt = (int)pc_le32(t + tn - 8), w = t[tn - 4] | (t[tn - 3] << 8), h = t[tn - 2] | (t[tn - 1] << 8);
                        int bpt = bits_per_texel(fmt);
                        size_t rawn = (size_t)w * h * bpt / 8;
                        size_t palbytes = pc_le32(p + 4);
                        if (palbytes > pn - 8)
                            palbytes = pn - 8;
                        int npal = pal_entries(fmt);
                        if (bpt && w >= 8 && h >= 8 && w <= 1024 && h <= 1024 && 8 + rawn <= tn - 8 && palbytes >= 2) {
                            size_t usepal = palbytes < (size_t)npal * 2 ? palbytes : (size_t)npal * 2;
                            uint32_t crc = 0xffffffffu;
                            for (size_t k = 0; k < rawn; k++)
                                crc = dsp_crc_byte(crc, t[8 + k]);
                            crc = ~crc;
                            int dup = 0;
                            for (int e = 0; e < nj; e++)
                                if (jobs[e].e.crc == crc && jobs[e].e.pal_len == usepal && !memcmp(jobs[e].e.pal, p + 8, usepal)) {
                                    dup = 1;
                                    break;
                                }
                            if (!dup) {
                                Job *j = &jobs[nj++];
                                TEnt *e = &j->e;
                                decode(fmt, w, h, t + 8, p + 8, (int)(usepal / 2), &j->im);
                                e->crc = crc;
                                e->w = (uint16_t)w;
                                e->h = (uint16_t)h;
                                e->fmt = (uint8_t)fmt;
                                e->S = (uint8_t)((w > 64 || h > 64) ? 2 : 4);
                                e->pal_len = (uint16_t)usepal;
                                memcpy(e->pal, p + 8, usepal);
                                j->cutout = fmt == 2 || fmt == 3 || fmt == 4;
                            }
                        }
                    }
                    free(t);
                    free(p);
                }
            }
        }
        free(d);
    }
    free(l.p);
    Pool pool = {jobs, nj, 0, 0, progress}; /* pass 2: enhance in parallel */
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int nt = (int)si.dwNumberOfProcessors;
    if (nt < 1)
        nt = 1;
    if (nt > 16)
        nt = 16;
    HANDLE th[16];
    for (int i = 0; i < nt; i++)
        th[i] = CreateThread(0, 0, worker, &pool, 0, 0);
    WaitForMultipleObjects((DWORD)nt, th, TRUE, INFINITE);
    for (int i = 0; i < nt; i++)
        CloseHandle(th[i]);
    snprintf(path, sizeof path, "%s/data/textures_hd", game_dir);
    _mkdir(path);
    snprintf(path, sizeof path, "%s/data/textures_hd/tex.hd", game_dir);
    FILE *out = fopen(path, "wb");
    if (!out) {
        for (int i = 0; i < nj; i++)
            free(jobs[i].px);
        free(jobs);
        PC_FAIL("cannot write %s", path);
    }
    uint32_t hdr[4] = {TEX_MAGIC, 1, (uint32_t)nj, 0};
    uint32_t off = (uint32_t)(16 + (size_t)nj * sizeof(TEnt));
    fwrite(hdr, 4, 4, out);
    fseek(out, (long)off, SEEK_SET);
    for (int i = 0; i < nj; i++) { /* pass 3: pixels (RGB, or RGBA when some alpha is not 255) */
        Job *j = &jobs[i];
        TEnt *e = &j->e;
        size_t n = (size_t)e->w * e->S * e->h * e->S;
        e->off = off;
        e->flags = j->has_alpha ? 1 : 0;
        for (size_t k = 0; k < n; k++)
            fwrite(j->px + k * 4, 1, j->has_alpha ? 4 : 3, out);
        off += (uint32_t)(n * (j->has_alpha ? 4 : 3));
        free(j->px);
    }
    hdr[3] = off;
    fseek(out, 0, SEEK_SET);
    fwrite(hdr, 4, 4, out);
    for (int i = 0; i < nj; i++)
        fwrite(&jobs[i].e, sizeof(TEnt), 1, out);
    fclose(out);
    free(jobs);
    return 0;
}

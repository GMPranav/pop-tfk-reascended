#include "textrun.h"
#include "pc.h"
#include "pc_env.h"
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the game's pixel fonts (TNOF): 12 byte header, 256 advance widths, 256 u16 glyph offsets, glyphs = width x height nibbles, column major, low nibble first.
        Values: 0 transparent, 1 core (the character itself, 1 px stems), 2 halo (the outline). ---- */
typedef struct {
    int w, c0, cminy, cmaxy, cmaxx, ncore;
    uint8_t *px;
} Glyph; /* px: h rows x w columns of levels */
typedef struct {
    const char *file, *face;
    int weight, h, outline, state;
    Glyph g[256];
} Font; /* state 0 not loaded, 1 ok, -1 failed; outline 0: 1 bit glyphs (value 1 = ink) */
/* faces from fitting the advance widths to the Windows fonts (the dialogue fonts are Tahoma at 10 / 13 px) */
#define NFONTS 7
static Font fonts[NFONTS] = {{.file = "tahomaoutline0", .face = "Tahoma", .weight = 400, .h = 16, .outline = 1},
                             {.file = "timesnewromanboldoutline", .face = "Trajan Pro", .weight = 700, .h = 32, .outline = 1},
                             {.file = "font_dialogue", .face = "Tahoma", .weight = 400, .h = 16, .outline = 0},
                             {.file = "font_dialogue_tah", .face = "Tahoma", .weight = 400, .h = 16, .outline = 0},
                             {.file = "font_dialogue_14", .face = "Tahoma", .weight = 400, .h = 16, .outline = 0},
                             {.file = "fontregular", .face = "Tahoma", .weight = 400, .h = 16, .outline = 0},
                             {.file = "timesnewromanbold", .face = "Times New Roman", .weight = 700, .h = 32, .outline = 0}};

/* is a typeface installed? (a missing face would silently be replaced by GDI with an unrelated one) */
static int CALLBACK face_found(const LOGFONTA *lf, const TEXTMETRICA *tm, DWORD type, LPARAM found) {
    (void)lf;
    (void)tm;
    (void)type;
    *(int *)found = 1;
    return 0;
}
static int face_installed(const char *face) {
    LOGFONTA lf = {.lfCharSet = DEFAULT_CHARSET};
    snprintf(lf.lfFaceName, sizeof lf.lfFaceName, "%s", face);
    int found = 0;
    HDC dc = GetDC(0);
    EnumFontFamiliesExA(dc, &lf, face_found, (LPARAM)&found, 0);
    ReleaseDC(0, dc);
    return found;
}

static Font *font_at(int k) {
    Font *f = &fonts[k];
    if (f->state)
        return f->state > 0 ? f : 0;
    f->state = -1;
    if (!face_installed(f->face))
        f->face = "Times New Roman"; /* Trajan Pro (menu titles) does not come with Windows */
    char path[900];
    snprintf(path, sizeof path, "%s/data/files/font/%s", pc_game_dir, f->file);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return 0;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *d = (uint8_t *)malloc((size_t)n);
    if (!d || fread(d, 1, (size_t)n, fp) != (size_t)n || n < 780 || memcmp(d, "TNOF", 4)) {
        fclose(fp);
        free(d);
        return 0;
    }
    fclose(fp);
    int H = d[8] | (d[9] << 8);
    if (H != f->h) {
        free(d);
        return 0;
    }
    for (int c = 33; c < 256; c++) {
        int w = d[12 + c];
        if (!w)
            continue;
        uint32_t off = 780 + (d[268 + 2 * c] | (d[269 + 2 * c] << 8));
        if (off + (uint32_t)w * H / 2 > (uint32_t)n)
            continue;
        Glyph *g = &f->g[c];
        g->w = w;
        g->px = (uint8_t *)calloc((size_t)w * H, 1);
        g->c0 = 1 << 20;
        g->cminy = H;
        g->cmaxy = -1;
        g->cmaxx = -1;
        for (int x = 0; x < w; x++)
            for (int y = 0; y < H; y++) {
                int i = x * H + y;
                uint8_t b = d[off + i / 2];
                int v = (i & 1) ? b >> 4 : b & 15;
                g->px[y * w + x] = (uint8_t)v;
                if (v == 1) {
                    g->ncore++;
                    if (x < g->c0)
                        g->c0 = x;
                    if (x > g->cmaxx)
                        g->cmaxx = x;
                    if (y < g->cminy)
                        g->cminy = y;
                    if (y > g->cmaxy)
                        g->cmaxy = y;
                }
            }
    }
    free(d);
    f->state = 1;
    return f;
}

/* ---- decoding: leftmost unexplained core pixel -> the glyph whose core pixels all lie on core pixels of the image (best hit count) ---- */
typedef struct {
    int c, ox;
} Placed;
static int decode(const Font *f, const uint8_t *lv, int W, int H, Placed *out, int maxn) {
    uint8_t *expl = (uint8_t *)calloc((size_t)W * H, 1);
    int n = 0, ok = 1;
    for (;;) {
        int cx = -1;
        for (int x = 0; x < W && cx < 0; x++)
            for (int y = 0; y < H; y++)
                if (lv[y * W + x] == 1 && !expl[y * W + x]) {
                    cx = x;
                    break;
                }
        if (cx < 0)
            break;
        int best = -(1 << 28), bc = 0, box = 0;
        for (int c = 33; c < 256; c++) {
            const Glyph *g = &f->g[c];
            if (!g->px || !g->ncore)
                continue;
            int ox = cx - g->c0;
            if (ox < 0 || ox + g->w > W)
                continue;
            int hit = 0, miss = 0, fresh = 0;
            for (int y = g->cminy; y <= g->cmaxy; y++)
                for (int x = 0; x < g->w; x++)
                    if (g->px[y * g->w + x] == 1) {
                        if (lv[y * W + ox + x] == 1) {
                            hit++;
                            if (!expl[y * W + ox + x])
                                fresh++;
                        } else
                            miss++;
                    }
            if (miss > 0 || !fresh)
                continue;
            int extra = 0; /* core pixels of the image inside the glyph's box that the glyph does not have (S inside 8) */
            for (int y = g->cminy; y <= g->cmaxy; y++)
                for (int x = g->c0; x <= g->cmaxx; x++)
                    if (lv[y * W + ox + x] == 1 && g->px[y * g->w + x] != 1)
                        extra++;
            int sc = hit * 4 - extra * 4;
            if (sc > best) {
                best = sc;
                bc = c;
                box = ox;
            }
        }
        if (!bc || n >= maxn) {
            if (pc_env->trace_text) {
                char tmp[128];
                int kn = n < 127 ? n : 127;
                for (int k = 0; k < kn; k++)
                    tmp[k] = (char)out[k].c;
                tmp[kn] = 0;
                fprintf(stderr, "[text] decode stuck at x %d after %d glyphs (\"%s\") in font %s\n", cx, n, tmp, f->file);
            }
            ok = 0;
            break;
        }
        const Glyph *g = &f->g[bc];
        for (int y = g->cminy; y <= g->cmaxy; y++)
            for (int x = 0; x < g->w; x++)
                if (g->px[y * g->w + x] == 1)
                    expl[y * W + box + x] = 1;
        out[n].c = bc;
        out[n].ox = box;
        n++;
    }
    free(expl);
    return ok ? n : -1;
}

/* ---- the TTF glyph: coverage 0..1 resampled so that its ink box covers the given target box (output pixels) ---- */
static int ink_box(const uint8_t *cov, int w, int h, int *x0, int *y0, int *x1, int *y1) {
    int ax = w, ay = h, bx = -1, by = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (cov[y * w + x] > 40) {
                if (x < ax)
                    ax = x;
                if (x > bx)
                    bx = x;
                if (y < ay)
                    ay = y;
                if (y > by)
                    by = y;
            }
    if (bx < 0)
        return 0;
    *x0 = ax;
    *y0 = ay;
    *x1 = bx + 1;
    *y1 = by + 1;
    return 1;
}
/* The glyph of the TTF face at a uniform scale (output pixels per master pixel), so letters keep their real proportions: *oh / *ow = size of the coverage, *top = the
   distance of its first row above (negative) or below the baseline in output pixels. The scale of a font comes from its capital H against the pixel font's H. */
static HDC gdi_dc(void) {
    static HDC dc;
    static int tried;
    if (!dc && !tried) {
        tried = 1;
        dc = CreateCompatibleDC(0);
        SetMapMode(dc, MM_TEXT);
    }
    return dc;
}
static float *ttf_glyph_s(const Font *f, int c, float scale, int *ow, int *oh, float *top, float *hmaster) {
    HDC dc = gdi_dc();
    if (!dc)
        return 0;
    const int S = 96; /* em size of the master bitmap */
    HFONT hf = CreateFontA(-S, 0, 0, 0, f->weight, 0, 0, 0, ANSI_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                           DEFAULT_PITCH, f->face);
    if (!hf)
        return 0;
    HGDIOBJ old = SelectObject(dc, hf);
    char ch = (char)c;
    SIZE sz;
    GetTextExtentPoint32A(dc, &ch, 1, &sz);
    TEXTMETRICA tm;
    GetTextMetricsA(dc, &tm);
    int bw = sz.cx + 2 * S / 4, bh = sz.cy + S / 2;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = bw;
    bi.bmiHeader.biHeight = -bh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = 0;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, 0, 0);
    float *out = 0;
    if (bmp && bits) {
        HGDIOBJ ob = SelectObject(dc, bmp);
        memset(bits, 0, (size_t)bw * bh * 4);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        TextOutA(dc, S / 4, S / 4, &ch, 1);
        GdiFlush();
        uint8_t *cov = (uint8_t *)malloc((size_t)bw * bh);
        const uint8_t *p = (const uint8_t *)bits;
        for (int i = 0; i < bw * bh; i++)
            cov[i] = p[i * 4 + 1];
        int x0, y0, x1, y1;
        if (ink_box(cov, bw, bh, &x0, &y0, &x1, &y1)) {
            if (hmaster)
                *hmaster = (float)(y1 - y0);
            if (scale > 0) {
                *ow = (int)ceilf((x1 - x0) * scale) + 1;
                *oh = (int)ceilf((y1 - y0) * scale) + 1;
                *top = (y0 - (S / 4 + tm.tmAscent)) * scale;
                out = (float *)calloc((size_t)*ow * *oh, sizeof(float));
                float inv = 1.0f / scale;
                for (int y = 0; y < *oh; y++)
                    for (int x = 0; x < *ow; x++) { /* box filter over the source area of the output pixel */
                        float ax = x0 + x * inv, bx = ax + inv, ay = y0 + y * inv, by = ay + inv, acc = 0, wsum = 0;
                        for (int yy = (int)ay; yy < (int)ceilf(by) && yy < bh; yy++)
                            for (int xx = (int)ax; xx < (int)ceilf(bx) && xx < bw; xx++) {
                                float wx = fminf(bx, xx + 1) - fmaxf(ax, xx), wy = fminf(by, yy + 1) - fmaxf(ay, yy), w = wx * wy;
                                if (w <= 0)
                                    continue;
                                acc += w * cov[yy * bw + xx] / 255.0f;
                                wsum += w;
                            }
                        out[y * *ow + x] = wsum > 0 ? acc / wsum : 0;
                    }
            }
        }
        free(cov);
        SelectObject(dc, ob);
    }
    if (bmp)
        DeleteObject(bmp);
    SelectObject(dc, old);
    DeleteObject(hf);
    return out;
}
static float font_scale(const Font *f) { /* DS pixels per master pixel: the capital H of the pixel font against the TTF one */
    int ow, oh;
    float top, hm = 0;
    free(ttf_glyph_s(f, 'H', 0, &ow, &oh, &top, &hm));
    const Glyph *g = &f->g['H'];
    if (hm <= 0 || !g->px)
        return 0;
    return (float)(g->cmaxy - g->cminy + 1) / hm;
}

/* A whole line through the real font: one baseline, natural glyph shapes and kerning; only the tracking is adjusted so the line is as wide as the original pixel text.
   Returns coverage (*ow x *oh output pixels at `scale` per master pixel); *left = ink left edge offset, *top = first row relative to the baseline (output pixels). */
static float *ttf_line(const Font *f, const char *str, int n, float scale, float target_master, int *ow, int *oh, float *left, float *top) {
    HDC dc = gdi_dc();
    if (!dc)
        return 0;
    const int S = 96;
    HFONT hf = CreateFontA(-S, 0, 0, 0, f->weight, 0, 0, 0, ANSI_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                           DEFAULT_PITCH, f->face);
    if (!hf)
        return 0;
    HGDIOBJ old = SelectObject(dc, hf);
    SIZE sz;
    GetTextExtentPoint32A(dc, str, n, &sz);
    TEXTMETRICA tm;
    GetTextMetricsA(dc, &tm);
    int extra = 0;
    (void)target_master; /* natural spacing: fitting the width made the tracking jump between typewriter frames */
    if (extra < -S / 6)
        extra = -S / 6;
    if (extra > S / 2)
        extra = S / 2;
    SetTextCharacterExtra(dc, extra);
    int bw = sz.cx + extra * n + S, bh = sz.cy + S / 2;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = bw;
    bi.bmiHeader.biHeight = -bh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = 0;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, 0, 0);
    float *out = 0;
    if (bmp && bits) {
        HGDIOBJ ob = SelectObject(dc, bmp);
        memset(bits, 0, (size_t)bw * bh * 4);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        TextOutA(dc, S / 2, S / 4, str, n);
        GdiFlush();
        uint8_t *cov = (uint8_t *)malloc((size_t)bw * bh);
        const uint8_t *p = (const uint8_t *)bits;
        for (int i = 0; i < bw * bh; i++)
            cov[i] = p[i * 4 + 1];
        int x0, y0, x1, y1;
        if (ink_box(cov, bw, bh, &x0, &y0, &x1, &y1)) {
            /* the box of the whole line must not cut descenders: y range from the real rows with ink */
            *ow = (int)ceilf((x1 - x0) * scale) + 1;
            *oh = (int)ceilf((y1 - y0) * scale) + 1;
            *left = 0;
            *top = (y0 - (S / 4 + tm.tmAscent)) * scale;
            out = (float *)calloc((size_t)*ow * *oh, sizeof(float));
            float inv = 1.0f / scale;
            for (int y = 0; y < *oh; y++)
                for (int x = 0; x < *ow; x++) {
                    float ax = x0 + x * inv, bx = ax + inv, ay = y0 + y * inv, by = ay + inv, acc = 0, wsum = 0;
                    for (int yy = (int)ay; yy < (int)ceilf(by) && yy < bh; yy++)
                        for (int xx = (int)ax; xx < (int)ceilf(bx) && xx < bw; xx++) {
                            float wx = fminf(bx, xx + 1) - fmaxf(ax, xx), wy = fminf(by, yy + 1) - fmaxf(ay, yy), w = wx * wy;
                            if (w <= 0)
                                continue;
                            acc += w * cov[yy * bw + xx] / 255.0f;
                            wsum += w;
                        }
                    out[y * *ow + x] = wsum > 0 ? acc / wsum : 0;
                }
        }
        free(cov);
        SelectObject(dc, ob);
    }
    if (bmp)
        DeleteObject(bmp);
    SelectObject(dc, old);
    DeleteObject(hf);
    return out;
}

/* ---- run cache ---- */
typedef struct {
    uint64_t key;
    int ok, count;
    unsigned batch;
    uint32_t *buf[16];
} Entry;
#define NENT 256
static Entry ents[NENT];
static unsigned next_ent, cur_batch = 1;
void pc_textrun_begin(void) {
    cur_batch++;
}

static void free_entry(Entry *e) {
    for (int i = 0; i < 16; i++) {
        free(e->buf[i]);
        e->buf[i] = 0;
    }
    e->key = 0;
}

static void render_run(const Font *f, const Placed *pl, int np, int W, int H, uint32_t colcore, uint32_t colhalo, int N, const int *bw,
                       int count, Entry *e) {
    int OW = W * N, OH = H * N;
    float *fill = (float *)calloc((size_t)OW * OH, sizeof(float));
    if (f->outline) {
        /* outlined (menu) fonts: every glyph is fitted to the ink box of its pixel glyph (their widths are stylised, the pixel layout is the reference) */
        float ks = font_scale(f);
        if (ks <= 0) {
            free(fill);
            e->ok = 0;
            return;
        }
        int baseline = (f->g['H'].cmaxy + 1) * N;
        for (int k = 0; k < np; k++) {
            const Glyph *g = &f->g[pl[k].c];
            int gw, gh;
            float top;
            float *cv = ttf_glyph_s(f, pl[k].c, ks * N, &gw, &gh, &top, 0);
            if (!cv) {
                free(fill);
                e->ok = 0;
                return;
            }
            float cx =
                (pl[k].ox + (g->c0 + g->cmaxx + 1) * 0.5f) * N; /* uniform scale: stems keep their weight; centred on the pixel glyph */
            int tx = (int)floorf(cx - gw * 0.5f + 0.5f), ty = (int)floorf(baseline + top + 0.5f);
            for (int y = 0; y < gh; y++)
                for (int x = 0; x < gw; x++) {
                    int X = tx + x, Y = ty + y;
                    if (X < 0 || X >= OW || Y < 0 || Y >= OH)
                        continue;
                    float v = cv[y * gw + x];
                    if (v > fill[Y * OW + X])
                        fill[Y * OW + X] = v;
                }
            free(cv);
        }
    } else {
        float ks = font_scale(f);
        if (ks <= 0) {
            free(fill);
            e->ok = 0;
            return;
        }
        int baseline = (f->g['H'].cmaxy + 1) * N; /* the row below the capital H */
        char str[160];
        int ns = 0;
        float inkL = 1e9f, inkR = -1e9f;
        for (int k = 0; k < np && ns < 150; k++) {
            const Glyph *g = &f->g[pl[k].c];
            if (k) {
                int gap = pl[k].ox - (pl[k - 1].ox + f->g[pl[k - 1].c].w);
                if (gap >= 2)
                    str[ns++] = ' ';
            } /* word gaps (the decoder drops blanks) */
            str[ns++] = (char)pl[k].c;
            float l = (float)(pl[k].ox + g->c0), r = (float)(pl[k].ox + g->cmaxx + 1);
            if (l < inkL)
                inkL = l;
            if (r > inkR)
                inkR = r;
        }
        if (pc_env->trace_text) {
            fprintf(stderr, "[line] \"%.*s\" inkL %.0f inkR %.0f W %d ks %.3f ox:", ns, str, inkL, inkR, W, ks);
            for (int k = 0; k < np; k++)
                fprintf(stderr, " %d", pl[k].ox);
            fputc('\n', stderr);
        }
        int gw, gh;
        float left, top;
        float *cv = ttf_line(f, str, ns, ks * N, (inkR - inkL) / ks, &gw, &gh, &left, &top);
        if (!cv) {
            free(fill);
            e->ok = 0;
            return;
        }
        int tx = (int)floorf(inkL * N + 0.5f), ty = (int)floorf(baseline + top + 0.5f);
        for (int y = 0; y < gh; y++)
            for (int x = 0; x < gw; x++) {
                int X = tx + x, Y = ty + y;
                if (X < 0 || X >= OW || Y < 0 || Y >= OH)
                    continue;
                fill[Y * OW + X] = cv[y * gw + x];
            }
        free(cv);
    }
    int R = (f->outline || colhalo != colcore) ? N : 0; /* the halo is one DS pixel wide (1 bit fonts have none) */
    float *halo = (float *)calloc((size_t)OW * OH, sizeof(float));
    for (int y = 0; y < OH; y++)
        for (int x = 0; x < OW; x++) {
            float best = fill[y * OW + x];
            for (int dy = -R; dy <= R; dy++)
                for (int dx = -R; dx <= R; dx++) {
                    int X = x + dx, Y = y + dy;
                    if (X < 0 || X >= OW || Y < 0 || Y >= OH)
                        continue;
                    float d = sqrtf((float)(dx * dx + dy * dy)), fall = R + 0.5f - d;
                    if (fall <= 0)
                        continue;
                    if (R == 0)
                        fall = 1;
                    if (fall > 1)
                        fall = 1;
                    float v = fill[Y * OW + X] * fall;
                    if (v > best)
                        best = v;
                }
            halo[y * OW + x] = best;
        }
    int x0 = 0;
    for (int i = 0; i < count; i++) {
        uint32_t *b = (uint32_t *)malloc((size_t)bw[i] * N * OH * 4);
        e->buf[i] = b;
        for (int y = 0; y < OH; y++)
            for (int x = 0; x < bw[i] * N; x++) {
                float F = fill[y * OW + x0 + x], Hh = halo[y * OW + x0 + x], a = Hh; /* a: union coverage; F is part of it */
                if (a < 0.01f) {
                    b[y * bw[i] * N + x] = 0;
                    continue;
                }
                float t = F >= a ? 1.0f : F / a; /* share of the fill inside the covered area */
                float r = ((colcore >> 16) & 255) * t + ((colhalo >> 16) & 255) * (1 - t),
                      gg = ((colcore >> 8) & 255) * t + ((colhalo >> 8) & 255) * (1 - t),
                      bl = (colcore & 255) * t + (colhalo & 255) * (1 - t);
                b[y * bw[i] * N + x] = ((uint32_t)(a * 255 + 0.5f) << 24) | ((uint32_t)(r + 0.5f) << 16) | ((uint32_t)(gg + 0.5f) << 8) |
                                       (uint32_t)(bl + 0.5f);
            }
        x0 += bw[i] * N;
    }
    free(fill);
    free(halo);
    e->ok = 1;
    e->count = count;
}

int pc_textrun_get(const uint32_t *const *spr, const int *bw, int count, int bh, int N, const uint32_t **out) {
    if (count < 1 || count > 16 || N < 1)
        return 0;
    int W = 0;
    for (int i = 0; i < count; i++)
        W += bw[i];
    uint64_t key = 0x9e3779b97f4a7c15ull ^ ((uint64_t)N << 40) ^ ((uint64_t)bh << 32) ^ (uint64_t)W;
    for (int i = 0; i < count; i++)
        for (int k = 0; k < bw[i] * bh; k++) {
            key ^= spr[i][k];
            key *= 0xff51afd7ed558ccdull;
            key ^= key >> 32;
        }
    if (!key)
        key = 1;
    for (int k = 0; k < NENT; k++)
        if (ents[k].key == key) {
            if (!ents[k].ok)
                return 0;
            ents[k].batch = cur_batch;
            for (int i = 0; i < count; i++)
                out[i] = ents[k].buf[i];
            return 1;
        }
    Entry *e = &ents[next_ent++ % NENT];
    while (e->batch == cur_batch)
        e = &ents[next_ent++ % NENT]; /* the caller still holds the pictures of this batch */
    free_entry(e);
    e->key = key;
    e->ok = 0;
    e->batch = cur_batch;
    uint32_t cols[3] = {0};
    int nc = 0, bad = 0;
    for (int i = 0; i < count && !bad; i++)
        for (int k = 0; k < bw[i] * bh; k++) {
            uint32_t c = spr[i][k];
            if (!(c >> 24))
                continue;
            c |= 0xff000000u;
            int j;
            for (j = 0; j < nc; j++)
                if (cols[j] == c)
                    break;
            if (j == nc) {
                if (nc == 2) {
                    bad = 1;
                    break;
                }
                cols[nc++] = c;
            }
        }
    if (bad || nc == 0)
        return 0;
    uint8_t *lv = (uint8_t *)calloc((size_t)W * bh, 1);
    Placed pl[128];
    int np = -1;
    const Font *f = 0;
    uint32_t core = 0, halo = 0;
    for (int k = 0; k < NFONTS && np < 0; k++) { /* every font of this height; 1 colour = a 1 bit font, 2 colours = an outlined one */
        Font *ft = font_at(k);
        if (!ft || ft->h != bh || (nc == 1 && ft->outline != 0))
            continue;
        for (int which = 0; which < nc && np < 0; which++) { /* which of the two colours is the core */
            int x0 = 0;
            memset(lv, 0, (size_t)W * bh);
            for (int i = 0; i < count; i++) {
                for (int y = 0; y < bh; y++)
                    for (int x = 0; x < bw[i]; x++) {
                        uint32_t c = spr[i][y * bw[i] + x];
                        if (!(c >> 24))
                            continue;
                        c |= 0xff000000u;
                        lv[y * W + x0 + x] = (c == cols[which]) ? 1 : 2;
                    }
                x0 += bw[i];
            }
            int n2 = decode(ft, lv, W, bh, pl, 128);
            if (n2 > 0) {
                np = n2;
                f = ft;
                core = cols[which];
                halo = nc == 2 ? cols[1 - which] : cols[0];
            }
        }
    }
    if (np > 0) {
        if (pc_env->trace_text) {
            char s[130];
            for (int k = 0; k < np; k++)
                s[k] = (char)pl[k].c;
            s[np] = 0;
            fprintf(stderr, "[text] font %s run of %d sprites (%d px): \"%s\" core %06x halo %06x\n", f->file, count, W, s, core & 0xffffff,
                    halo & 0xffffff);
        }
        render_run(f, pl, np, W, bh, core, halo, N, bw, count, e);
    } else if (pc_env->trace_text)
        fprintf(stderr, "[text] run of %d sprites (%d px, height %d, %d colours %06x %06x): not decoded\n", count, W, bh, nc,
                cols[0] & 0xffffff, cols[1] & 0xffffff);
    free(lv);
    if (!e->ok)
        return 0;
    for (int i = 0; i < count; i++)
        out[i] = e->buf[i];
    return 1;
}

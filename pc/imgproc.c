/* Shared image operators for the remaster steps (texture extraction and the 2D layer upscaler). */
#include "imgproc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int img_wrapi(int i, int n, int periodic) {
    if (periodic) {
        i %= n;
        return i < 0 ? i + n : i;
    }
    return i < 0 ? 0 : i >= n ? n - 1 : i;
}

static double sinc(double x) {
    if (x == 0)
        return 1;
    x *= M_PI;
    return sin(x) / x;
}
static double lanczos3(double x) {
    return (x > -3 && x < 3) ? sinc(x) * sinc(x / 3) : 0;
}

/* separable Lanczos-3 upsampling of a plane with `ch` channels by an integer factor */
float *img_upsample(const float *src, int w, int h, int ch, int S, int periodic) {
    int W = w * S, H = h * S;
    float *tmp = (float *)malloc((size_t)W * h * ch * sizeof(float)), *dst = (float *)malloc((size_t)W * H * ch * sizeof(float));
    float wt[8][6];
    for (int ph = 0; ph < S; ph++) { /* tap weights for each output phase */
        double pos = (ph + 0.5) / S - 0.5, sum = 0;
        for (int t = 0; t < 6; t++) {
            wt[ph][t] = (float)lanczos3(pos - (t - 2));
            sum += wt[ph][t];
        }
        for (int t = 0; t < 6; t++)
            wt[ph][t] = (float)(wt[ph][t] / sum);
    }
    for (int y = 0; y < h; y++)
        for (int X = 0; X < W; X++) {
            int sx = X / S, ph = X % S;
            for (int k = 0; k < ch; k++) {
                float v = 0;
                for (int t = 0; t < 6; t++)
                    v += wt[ph][t] * src[(y * w + img_wrapi(sx + t - 2, w, periodic)) * ch + k];
                tmp[(y * W + X) * ch + k] = v;
            }
        }
    for (int Y = 0; Y < H; Y++) {
        int sy = Y / S, ph = Y % S;
        for (int X = 0; X < W; X++)
            for (int k = 0; k < ch; k++) {
                float v = 0;
                for (int t = 0; t < 6; t++)
                    v += wt[ph][t] * tmp[(img_wrapi(sy + t - 2, h, periodic) * W + X) * ch + k];
                dst[(Y * W + X) * ch + k] = v;
            }
    }
    free(tmp);
    return dst;
}

/* ---- shared by the texture extraction and the 2D block upscaler ---- */
void img_bilateral(float *c, int w, int h, int periodic, float sigma, float *out) { /* 3x3 edge-preserving smoothing of an RGB plane */
    float inv2s = 1.0f / (2 * sigma * sigma);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float *p = c + (y * w + x) * 3;
            float s[3] = {0, 0, 0}, ws = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    const float *q = c + (img_wrapi(y + dy, h, periodic) * w + img_wrapi(x + dx, w, periodic)) * 3;
                    float d = (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]);
                    float wt = (dx || dy ? ((dx && dy) ? 0.5f : 0.7f) : 1.0f) * expf(-d * inv2s);
                    for (int k = 0; k < 3; k++)
                        s[k] += wt * q[k];
                    ws += wt;
                }
            for (int k = 0; k < 3; k++)
                out[(y * w + x) * 3 + k] = s[k] / ws;
        }
}

/* ---- edge-directed smoothing and clamped sharpening of the upsampled image ---- */
void img_blur_planes(const float *src, float *dst, int w, int h, int ch, float sigma, int periodic) {
    int r = (int)ceilf(3 * sigma);
    if (r < 1)
        r = 1;
    if (r > 24)
        r = 24;
    float k[49], sum = 0;
    for (int i = -r; i <= r; i++) {
        k[i + r] = expf(-(float)(i * i) / (2 * sigma * sigma));
        sum += k[i + r];
    }
    for (int i = 0; i <= 2 * r; i++)
        k[i] /= sum;
    float *tmp = (float *)malloc((size_t)w * h * ch * sizeof(float));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < ch; c++) {
                float s = 0;
                for (int i = -r; i <= r; i++)
                    s += k[i + r] * src[(y * w + img_wrapi(x + i, w, periodic)) * ch + c];
                tmp[(y * w + x) * ch + c] = s;
            }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < ch; c++) {
                float s = 0;
                for (int i = -r; i <= r; i++)
                    s += k[i + r] * tmp[(img_wrapi(y + i, h, periodic) * w + x) * ch + c];
                dst[(y * w + x) * ch + c] = s;
            }
    free(tmp);
}

static void sample_bilinear(const float *img, int w, int h, int ch, float x, float y, int periodic, float *out) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    int xa = img_wrapi(x0, w, periodic), xb = img_wrapi(x0 + 1, w, periodic), ya = img_wrapi(y0, h, periodic),
        yb = img_wrapi(y0 + 1, h, periodic);
    for (int c = 0; c < ch; c++)
        out[c] = (img[(ya * w + xa) * ch + c] * (1 - fx) + img[(ya * w + xb) * ch + c] * fx) * (1 - fy) +
                 (img[(yb * w + xa) * ch + c] * (1 - fx) + img[(yb * w + xb) * ch + c] * fx) * fy;
}

/* smooths along the local edge direction (structure tensor), leaving the profile across the edge alone, so the staircase of the 1-texel
   art becomes a clean line. gain scales the values to the 0..255 range used for the edge strength. */
void img_dir_smooth(float *img, int w, int h, int ch, float gain, int S, int periodic) {
    size_t n = (size_t)w * h;
    float *g = (float *)malloc(n * 4 * sizeof(float)), *gb = (float *)malloc(n * 4 * sizeof(float)),
          *J = (float *)malloc(n * 3 * sizeof(float)), *Jb = (float *)malloc(n * 3 * sizeof(float));
    for (size_t i = 0; i < n; i++) {
        float s = 0;
        for (int c = 0; c < ch; c++)
            s += img[i * ch + c];
        g[i] = gain * s / ch;
    }
    img_blur_planes(g, gb, w, h, 1, S * 0.5f, periodic);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
#define GB(dx, dy) gb[img_wrapi(y + (dy), h, periodic) * w + img_wrapi(x + (dx), w, periodic)]
            float gx = (GB(1, -1) + 2 * GB(1, 0) + GB(1, 1)) - (GB(-1, -1) + 2 * GB(-1, 0) + GB(-1, 1));
            float gy = (GB(-1, 1) + 2 * GB(0, 1) + GB(1, 1)) - (GB(-1, -1) + 2 * GB(0, -1) + GB(1, -1));
#undef GB
            size_t i = (size_t)y * w + x;
            J[i * 3] = gx * gx;
            J[i * 3 + 1] = gx * gy;
            J[i * 3 + 2] = gy * gy;
        }
    img_blur_planes(J, Jb, w, h, 3, S * 0.7f, periodic);
    float *src = (float *)malloc(n * ch * sizeof(float));
    memcpy(src, img, n * ch * sizeof(float));
    int half = S + 1;
    float wk[16], wsum = 0;
    for (int k = -half; k <= half; k++) {
        wk[k + half] = expf(-(float)(k * k) / (2 * (half * 0.55f) * (half * 0.55f)));
        wsum += wk[k + half];
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            float jxx = Jb[i * 3], jxy = Jb[i * 3 + 1], jyy = Jb[i * 3 + 2];
            float tr = jxx + jyy, root = sqrtf((jxx - jyy) * (jxx - jyy) + 4 * jxy * jxy), coh = root / (tr + 1e-3f),
                  en = sqrtf(tr) / 40.0f;
            if (en > 1)
                en = 1;
            float we = coh * en;
            if (we < 0.01f)
                continue; /* only real, straight edges are smoothed */
            float th = 0.5f * atan2f(2 * jxy, jxx - jyy), tx = -sinf(th), ty = cosf(th), acc[4] = {0, 0, 0, 0}, s[4];
            for (int k = -half; k <= half; k++) {
                sample_bilinear(src, w, h, ch, x + tx * k, y + ty * k, periodic, s);
                for (int c = 0; c < ch; c++)
                    acc[c] += wk[k + half] * s[c];
            }
            for (int c = 0; c < ch; c++)
                img[i * ch + c] = src[i * ch + c] * (1 - we) + acc[c] / wsum * we;
        }
    free(g);
    free(gb);
    free(J);
    free(Jb);
    free(src);
}

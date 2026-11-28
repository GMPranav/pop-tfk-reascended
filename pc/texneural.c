/* Native C++ / C neural super-resolution inference engine for TFK texture remaster.
   Loads trained weights (tfk_tex_model.bin) and runs forward inference on CPU:
     1. Head Conv3x3 (3 -> 48) + LeakyReLU
     2. 6 Residual Blocks (Conv3x3 -> LeakyReLU -> Conv3x3 -> Add)
     3. Global Residual Add
     4. PixelShuffle Upsampling (48 -> 192 -> PS(2x) -> 48 -> 192 -> PS(2x) -> 48)
     5. Tail Conv3x3 (48 -> 3)
     6. Base Residual Addition (Lanczos base + neural detail residual)
     7. Periodic seam wrapping and alpha preservation
*/

#pragma GCC optimize("O3")
#include "texneural.h"
#include "pc_util.h"
#include "imgproc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#if defined(__AVX2__) && defined(__FMA__)
#include <immintrin.h>
#endif

#define MODEL_MAGIC 0x54464b4d /* "TFKM" */

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t scale;
    uint32_t num_feats;
    uint32_t num_blocks;
    uint32_t num_layers;
    uint32_t total_floats;
    uint32_t reserved;
} ModelHeader;
#pragma pack(pop)

typedef struct {
    uint32_t in_c, out_c, ksize;
    float *w; /* out_c * in_c * ksize * ksize */
    float *b; /* out_c */
} ConvLayer;

static ModelHeader s_hdr;
static ConvLayer *s_layers = NULL;
static int s_num_layers = 0;
static int s_loaded = 0;

int pc_texneural_available(void) {
    return s_loaded;
}

int pc_texneural_scale(void) {
    return s_loaded ? (int)s_hdr.scale : 4;
}

void pc_texneural_cleanup(void) {
    if (s_layers) {
        for (int i = 0; i < s_num_layers; i++) {
            free(s_layers[i].w);
            free(s_layers[i].b);
        }
        free(s_layers);
        s_layers = NULL;
    }
    s_num_layers = 0;
    s_loaded = 0;
}

int pc_texneural_init(const char *model_path) {
    pc_texneural_cleanup();
    FILE *f = fopen(model_path, "rb");
    if (!f)
        return 0;

    if (fread(&s_hdr, sizeof(ModelHeader), 1, f) != 1) {
        fclose(f);
        return 0;
    }

    if (s_hdr.magic != MODEL_MAGIC || s_hdr.version != 1) {
        fclose(f);
        return 0;
    }

    s_num_layers = (int)s_hdr.num_layers;
    s_layers = (ConvLayer *)calloc((size_t)s_num_layers, sizeof(ConvLayer));
    if (!s_layers) {
        fclose(f);
        return 0;
    }

    for (int i = 0; i < s_num_layers; i++) {
        uint32_t lhdr[3];
        if (fread(lhdr, sizeof(uint32_t), 3, f) != 3) {
            pc_texneural_cleanup();
            fclose(f);
            return 0;
        }
        s_layers[i].in_c = lhdr[0];
        s_layers[i].out_c = lhdr[1];
        s_layers[i].ksize = lhdr[2];

        size_t w_count = (size_t)s_layers[i].out_c * s_layers[i].in_c * s_layers[i].ksize * s_layers[i].ksize;
        size_t b_count = (size_t)s_layers[i].out_c;

        float *raw_w = (float *)malloc(w_count * sizeof(float));
        s_layers[i].b = (float *)malloc(b_count * sizeof(float));

        if (!raw_w || !s_layers[i].b || fread(raw_w, sizeof(float), w_count, f) != w_count ||
            fread(s_layers[i].b, sizeof(float), b_count, f) != b_count) {
            free(raw_w);
            pc_texneural_cleanup();
            fclose(f);
            return 0;
        }

        /* Reorder weights from [out_c][in_c][k] to [out_c][k][in_c] for sequential vector access */
        s_layers[i].w = (float *)malloc(w_count * sizeof(float));
        int in_c = (int)s_layers[i].in_c, out_c = (int)s_layers[i].out_c;
        for (int oc = 0; oc < out_c; oc++) {
            for (int k = 0; k < 9; k++) {
                for (int ic = 0; ic < in_c; ic++) {
                    s_layers[i].w[(oc * 9 + k) * in_c + ic] = raw_w[(oc * in_c + ic) * 9 + k];
                }
            }
        }
        free(raw_w);
    }

    fclose(f);
    s_loaded = 1;
    return 1;
}

/* 2D 3x3 Convolution with periodic wrapping option and vectorized channel dot-products */
static void conv3x3(const float *src, int w, int h, const ConvLayer *l, int periodic, float *dst) {
    int in_c = (int)l->in_c;
    int out_c = (int)l->out_c;

    for (int y = 0; y < h; y++) {
        int y_prev = pc_wrapi(y - 1, h, periodic);
        int y_next = pc_wrapi(y + 1, h, periodic);

        for (int x = 0; x < w; x++) {
            int x_prev = pc_wrapi(x - 1, w, periodic);
            int x_next = pc_wrapi(x + 1, w, periodic);

            const float *p0 = src + (y_prev * w + x_prev) * in_c;
            const float *p1 = src + (y_prev * w + x) * in_c;
            const float *p2 = src + (y_prev * w + x_next) * in_c;

            const float *p3 = src + (y * w + x_prev) * in_c;
            const float *p4 = src + (y * w + x) * in_c;
            const float *p5 = src + (y * w + x_next) * in_c;

            const float *p6 = src + (y_next * w + x_prev) * in_c;
            const float *p7 = src + (y_next * w + x) * in_c;
            const float *p8 = src + (y_next * w + x_next) * in_c;

            const float *ptrs[9] = {p0, p1, p2, p3, p4, p5, p6, p7, p8};
            float *out_p = dst + (y * w + x) * out_c;

            for (int oc = 0; oc < out_c; oc++) {
                float sum = l->b[oc];
                const float *kw = l->w + oc * (9 * in_c);

#if defined(__AVX2__) && defined(__FMA__)
                __m256 acc0 = _mm256_setzero_ps();
                __m256 acc1 = _mm256_setzero_ps();
                for (int k = 0; k < 9; k++) {
                    const float *pk = ptrs[k];
                    const float *wk = kw + k * in_c;
                    int ic = 0;
                    for (; ic + 15 < in_c; ic += 16) {
                        acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(pk + ic), _mm256_loadu_ps(wk + ic), acc0);
                        acc1 = _mm256_fmadd_ps(_mm256_loadu_ps(pk + ic + 8), _mm256_loadu_ps(wk + ic + 8), acc1);
                    }
                    for (; ic + 7 < in_c; ic += 8) {
                        acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(pk + ic), _mm256_loadu_ps(wk + ic), acc0);
                    }
                    for (; ic < in_c; ic++) {
                        sum += pk[ic] * wk[ic];
                    }
                }
                __m256 comb = _mm256_add_ps(acc0, acc1);
                __m128 lo = _mm256_castps256_ps128(comb);
                __m128 hi = _mm256_extractf128_ps(comb, 1);
                __m128 s = _mm_add_ps(lo, hi);
                s = _mm_hadd_ps(s, s);
                s = _mm_hadd_ps(s, s);
                sum += _mm_cvtss_f32(s);
#else
                for (int k = 0; k < 9; k++) {
                    const float *pk = ptrs[k];
                    const float *wk = kw + k * in_c;
                    for (int ic = 0; ic < in_c; ic++) {
                        sum += pk[ic] * wk[ic];
                    }
                }
#endif
                out_p[oc] = sum;
            }
        }
    }
}

static void leaky_relu(float *buf, size_t count, float alpha) {
    for (size_t i = 0; i < count; i++) {
        if (buf[i] < 0.0f)
            buf[i] *= alpha;
    }
}

static void add_inplace(float *dst, const float *src, size_t count) {
    for (size_t i = 0; i < count; i++) {
        dst[i] += src[i];
    }
}

/* Sub-pixel convolution: transforms (H, W, C_out * 4) -> (H * 2, W * 2, C_out) */
static void pixel_shuffle_2x(const float *src, int w, int h, int c_out, float *dst) {
    int ow = w * 2;
    int src_step = c_out * 4;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const float *s_pixel = src + (y * w + x) * src_step;

            for (int c = 0; c < c_out; c++) {
                float v0 = s_pixel[c * 4 + 0];
                float v1 = s_pixel[c * 4 + 1];
                float v2 = s_pixel[c * 4 + 2];
                float v3 = s_pixel[c * 4 + 3];

                int dy0 = y * 2, dy1 = y * 2 + 1;
                int dx0 = x * 2, dx1 = x * 2 + 1;

                dst[(dy0 * ow + dx0) * c_out + c] = v0;
                dst[(dy0 * ow + dx1) * c_out + c] = v1;
                dst[(dy1 * ow + dx0) * c_out + c] = v2;
                dst[(dy1 * ow + dx1) * c_out + c] = v3;
            }
        }
    }
}

uint8_t *pc_texneural_enhance(const float *rgb, const float *alpha, int w, int h, int S, int periodic, int cutout, int *has_alpha) {
    if (!s_loaded || (S != (int)s_hdr.scale)) {
        return NULL;
    }

    int W = w * S, H = h * S;
    int num_feats = (int)s_hdr.num_feats;
    int num_blocks = (int)s_hdr.num_blocks;

    /* Normalize input RGB to [0, 1] */
    float *in_norm = (float *)malloc((size_t)w * h * 3 * sizeof(float));
    for (int i = 0; i < w * h * 3; i++) {
        in_norm[i] = rgb[i] / 255.0f;
    }

    /* Compute Lanczos base for additive residual formulation */
    float *base_rgb = img_upsample(rgb, w, h, 3, S, periodic);

    /* Allocate working buffers */
    size_t feat_size = (size_t)w * h * num_feats;
    float *feat_h = (float *)malloc(feat_size * sizeof(float));
    float *feat_res = (float *)malloc(feat_size * sizeof(float));
    float *feat_tmp = (float *)malloc(feat_size * sizeof(float));

    int layer_idx = 0;

    /* 1. Head Conv */
    conv3x3(in_norm, w, h, &s_layers[layer_idx++], periodic, feat_h);
    leaky_relu(feat_h, feat_size, 0.2f);
    free(in_norm);

    /* Save head features for global skip connection */
    float *feat_head = (float *)malloc(feat_size * sizeof(float));
    memcpy(feat_head, feat_h, feat_size * sizeof(float));

    /* 2. Residual Blocks */
    for (int b = 0; b < num_blocks; b++) {
        conv3x3(feat_h, w, h, &s_layers[layer_idx++], periodic, feat_tmp);
        leaky_relu(feat_tmp, feat_size, 0.2f);
        conv3x3(feat_tmp, w, h, &s_layers[layer_idx++], periodic, feat_res);
        add_inplace(feat_h, feat_res, feat_size);
    }

    /* 3. Body Conv */
    conv3x3(feat_h, w, h, &s_layers[layer_idx++], periodic, feat_res);
    add_inplace(feat_h, feat_head, feat_size);
    add_inplace(feat_h, feat_res, feat_size);

    free(feat_head);
    free(feat_res);
    free(feat_tmp);

    /* 4. Upsampling Stage (4x via two 2x PixelShuffle stages) */
    int cur_w = w, cur_h = h;
    float *cur_feat = feat_h;

    for (int s = 0; s < 2; s++) {
        size_t up_conv_size = (size_t)cur_w * cur_h * num_feats * 4;
        float *up_conv = (float *)malloc(up_conv_size * sizeof(float));
        conv3x3(cur_feat, cur_w, cur_h, &s_layers[layer_idx++], periodic, up_conv);

        int next_w = cur_w * 2, next_h = cur_h * 2;
        size_t next_size = (size_t)next_w * next_h * num_feats;
        float *next_feat = (float *)malloc(next_size * sizeof(float));

        pixel_shuffle_2x(up_conv, cur_w, cur_h, num_feats, next_feat);
        leaky_relu(next_feat, next_size, 0.2f);

        free(up_conv);
        free(cur_feat);
        cur_feat = next_feat;
        cur_w = next_w;
        cur_h = next_h;
    }

    /* 5. Tail Conv (num_feats -> 3) */
    float *detail_rgb = (float *)malloc((size_t)W * H * 3 * sizeof(float));
    conv3x3(cur_feat, W, H, &s_layers[layer_idx++], periodic, detail_rgb);
    free(cur_feat);

    /* 6. Base Residual Addition and Alpha Merging */
    float *ha = img_upsample(alpha, w, h, 1, S, periodic);
    for (int i = 0; i < W * H; i++) {
        ha[i] = ha[i] < 0.0f ? 0.0f : ha[i] > 1.0f ? 1.0f : ha[i];
    }

    uint8_t *out = (uint8_t *)malloc((size_t)W * H * 4);
    int any_alpha = 0;

    for (int i = 0; i < W * H; i++) {
        float a = ha[i];
        if (cutout) {
            float t = (a - 0.3f) / 0.4f;
            t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
            a = t * t * (3.0f - 2.0f * t);
        }

        for (int c = 0; c < 3; c++) {
            /* Neural detail is added to the base upscaled Lanczos colour */
            float v = base_rgb[i * 3 + c] + detail_rgb[i * 3 + c] * 255.0f;
            out[i * 4 + c] = (uint8_t)(v < 0.0f ? 0 : v > 255.0f ? 255 : (v + 0.5f));
        }

        out[i * 4 + 3] = (uint8_t)(a * 255.0f + 0.5f);
        if (out[i * 4 + 3] != 255) {
            any_alpha = 1;
        }
    }

    *has_alpha = any_alpha;
    free(base_rgb);
    free(detail_rgb);
    free(ha);

    return out;
}

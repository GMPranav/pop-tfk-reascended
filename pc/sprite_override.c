#pragma GCC diagnostic push /* third party headers: not ours to clean up */
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#include "stb_image.h"
#include "pc.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#pragma GCC diagnostic pop

#include "sprite_override.h"
#include "pc_env.h"
#include <direct.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint64_t hash;
    int w, h;
    uint8_t *rgba;
} CachedSprite;

#define MAX_CACHED_OVERRIDES 2048
#define IDX_BITS 13 /* open addressing index over the cached / missing hashes: no linear scans per lookup */
static CachedSprite s_cache[MAX_CACHED_OVERRIDES];
static int s_num_cached = 0;
static uint64_t s_missing[4096];
static int s_num_missing = 0;
static int16_t s_idx[1 << IDX_BITS]; /* 0 empty, n > 0: s_cache[n - 1], n < 0: s_missing[-n - 1] */
static int idx_find(uint64_t hash, int *slot) {
    unsigned i = (unsigned)((hash * 0x9e3779b97f4a7c15ull) >> (64 - IDX_BITS));
    for (;; i = (i + 1) & ((1 << IDX_BITS) - 1)) {
        int v = s_idx[i];
        *slot = (int)i;
        if (!v)
            return 0;
        if (v > 0 ? s_cache[v - 1].hash == hash : s_missing[-v - 1] == hash)
            return v;
    }
}

/* Resample an RGBA source image to target ARGB destination using alpha-weighted bilinear filtering */
static void resample_bilinear_argb(const uint8_t *src, int sw, int sh, uint32_t *dst, int dw, int dh) {
    float scale_x = (float)sw / (float)dw;
    float scale_y = (float)sh / (float)dh;

    for (int y = 0; y < dh; y++) {
        float sy = (y + 0.5f) * scale_y - 0.5f;
        int y0 = (int)floorf(sy);
        int y1 = y0 + 1;
        float fy = sy - (float)y0;
        if (y0 < 0)
            y0 = 0;
        if (y1 >= sh)
            y1 = sh - 1;

        for (int x = 0; x < dw; x++) {
            float sx = (x + 0.5f) * scale_x - 0.5f;
            int x0 = (int)floorf(sx);
            int x1 = x0 + 1;
            float fx = sx - (float)x0;
            if (x0 < 0)
                x0 = 0;
            if (x1 >= sw)
                x1 = sw - 1;

            const uint8_t *p00 = src + (y0 * sw + x0) * 4;
            const uint8_t *p10 = src + (y0 * sw + x1) * 4;
            const uint8_t *p01 = src + (y1 * sw + x0) * 4;
            const uint8_t *p11 = src + (y1 * sw + x1) * 4;

            float w00 = (1.0f - fx) * (1.0f - fy);
            float w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy;
            float w11 = fx * fy;

            float a00 = p00[3] / 255.0f, a10 = p10[3] / 255.0f;
            float a01 = p01[3] / 255.0f, a11 = p11[3] / 255.0f;

            float wa00 = w00 * a00, wa10 = w10 * a10;
            float wa01 = w01 * a01, wa11 = w11 * a11;
            float sum_wa = wa00 + wa10 + wa01 + wa11;

            float a = w00 * a00 + w10 * a10 + w01 * a01 + w11 * a11;
            if (a < 0.005f) {
                dst[y * dw + x] = 0;
                continue;
            }

            float inv = sum_wa > 1e-5f ? 1.0f / sum_wa : 0.0f;
            float r = (p00[0] * wa00 + p10[0] * wa10 + p01[0] * wa01 + p11[0] * wa11) * inv;
            float g = (p00[1] * wa00 + p10[1] * wa10 + p01[1] * wa01 + p11[1] * wa11) * inv;
            float b = (p00[2] * wa00 + p10[2] * wa10 + p01[2] * wa01 + p11[2] * wa11) * inv;

            uint32_t ur = (uint32_t)(r + 0.5f);
            if (ur > 255)
                ur = 255;
            uint32_t ug = (uint32_t)(g + 0.5f);
            if (ug > 255)
                ug = 255;
            uint32_t ub = (uint32_t)(b + 0.5f);
            if (ub > 255)
                ub = 255;
            uint32_t ua = (uint32_t)(a * 255.0f + 0.5f);
            if (ua >= 200)
                ua = 255;

            dst[y * dw + x] = (ua << 24) | (ur << 16) | (ug << 8) | ub;
        }
    }
}

static CachedSprite *find_or_load_override(uint64_t hash) {
    int slot, v = idx_find(hash, &slot);
    if (v > 0)
        return &s_cache[v - 1];
    if (v < 0)
        return NULL;

    char path[800];
    snprintf(path, sizeof path, "%s/data/textures_hd/sprites/%016llx.png", pc_game_dir, (unsigned long long)hash);

    int w = 0, h = 0, comp = 0;
    uint8_t *img = stbi_load(path, &w, &h, &comp, 4);

    if (!img) {
        /* Also check for .bmp */
        snprintf(path, sizeof path, "%s/data/textures_hd/sprites/%016llx.bmp", pc_game_dir, (unsigned long long)hash);
        img = stbi_load(path, &w, &h, &comp, 4);
    }

    if (!img) {
        if (s_num_missing < 4096) {
            s_missing[s_num_missing++] = hash;
            s_idx[slot] = (int16_t)-s_num_missing;
        }
        static int miss_logged = 0;
        if (miss_logged < 30 || pc_env->trace_sprite) {
            fprintf(stderr, "[sprite] MISS hash=%016llx (w=%d h=%d path=%s)\n", (unsigned long long)hash, w, h, path);
            miss_logged++;
        }
        return NULL;
    }

    fprintf(stderr, "[sprite] HIT! Loaded HD override for %016llx (%dx%d from %s)\n", (unsigned long long)hash, w, h, path);

    if (s_num_cached < MAX_CACHED_OVERRIDES) {
        CachedSprite *cs = &s_cache[s_num_cached++];
        cs->hash = hash;
        cs->w = w;
        cs->h = h;
        cs->rgba = img;
        s_idx[slot] = (int16_t)s_num_cached;
        return cs;
    }

    /* Fallback if cache full: free and fail */
    stbi_image_free(img);
    return NULL;
}

int pc_sprite_override_get(uint64_t hash, int tw, int th, uint32_t *dst) {
    if (pc_env->no_sprite_override)
        return 0;
    CachedSprite *cs = find_or_load_override(hash);
    if (!cs || !cs->rgba)
        return 0;

    resample_bilinear_argb(cs->rgba, cs->w, cs->h, dst, tw, th);
    return 1;
}

void pc_sprite_dump_if_enabled(uint64_t hash, const uint32_t *src, int w, int h) {
    static int check_env = 0, enabled = 0;
    if (!check_env) {
        check_env = 1;
        enabled = pc_env->dump_sprites != NULL;
    }
    if (!enabled)
        return;

    static uint64_t dumped[2048];
    static int num_dumped = 0;
    for (int i = 0; i < num_dumped; i++) {
        if (dumped[i] == hash)
            return;
    }
    if (num_dumped < 2048)
        dumped[num_dumped++] = hash;

    char dir[600];
    snprintf(dir, sizeof dir, "%s/data/textures_hd/sprites_dump", pc_game_dir);
    _mkdir(dir);

    char path[800];
    snprintf(path, sizeof path, "%s/%016llx.png", dir, (unsigned long long)hash);

    uint8_t *rgba = (uint8_t *)malloc((size_t)w * h * 4);
    if (!rgba)
        return;

    for (int i = 0; i < w * h; i++) {
        uint32_t c = src[i];
        rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        rgba[i * 4 + 2] = (uint8_t)(c & 255);
        rgba[i * 4 + 3] = (uint8_t)((c >> 24) & 255);
    }

    stbi_write_png(path, w, h, 4, rgba, w * 4);
    fprintf(stderr, "[sprite] Dumped sprite %016llx (%dx%d) to %s\n", (unsigned long long)hash, w, h, path);
    free(rgba);
}

int pc_png_write_rgba(const char *path, const uint8_t *rgba, int w, int h) {
    return stbi_write_png(path, w, h, 4, rgba, w * 4);
}

/* PC_CAPTURE: a sprite without an HD override is written once to <game>/data/capture/sprites/<hash>.png for tools/bake_captured.py */
void pc_sprite_capture(uint64_t hash, const uint32_t *src, int w, int h) {
    if (!pc_capture())
        return;
    static uint64_t done[4096];
    static int nd;
    for (int i = 0; i < nd; i++)
        if (done[i] == hash)
            return;
    if (nd < 4096)
        done[nd++] = hash;
    char dir[700], path[800];
    snprintf(dir, sizeof dir, "%s/data/capture", pc_game_dir);
    _mkdir(dir);
    snprintf(dir, sizeof dir, "%s/data/capture/sprites", pc_game_dir);
    _mkdir(dir);
    snprintf(path, sizeof path, "%s/%016llx.png", dir, (unsigned long long)hash);
    FILE *t = fopen(path, "rb");
    if (t) {
        fclose(t);
        return;
    }
    uint8_t *rgba = (uint8_t *)malloc((size_t)w * h * 4);
    if (!rgba)
        return;
    for (int i = 0; i < w * h; i++) {
        uint32_t c = src[i];
        rgba[i * 4] = (uint8_t)(c >> 16);
        rgba[i * 4 + 1] = (uint8_t)(c >> 8);
        rgba[i * 4 + 2] = (uint8_t)c;
        rgba[i * 4 + 3] = (uint8_t)(c >> 24);
    }
    pc_png_write_rgba(path, rgba, w, h);
    free(rgba);
}

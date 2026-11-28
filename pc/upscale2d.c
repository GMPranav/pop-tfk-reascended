/* Upscaler for the 2D layers (backgrounds, sprites, HUD, logos). Each layer of the 2D engines is rendered at the DS resolution and
   then rebuilt at N times the size with the same algorithmic enhancement as the texture remaster: Lanczos-3 interpolation in
   premultiplied colour, two rounds of iterative back-projection (edges regain the sharpness plain interpolation loses), a clamp to the
   local range of the source (no ringing) and an anti-aliased rebuild of the transparency mask.
   The layer is cut into 16x16 blocks with a 4 pixel border; every block is looked up by a hash of its source pixels, so static
   screens (menus, title, HUD) and repeating animation frames are enhanced once and then cost a table lookup. */
#include "imgproc.h"
#include <windows.h>
#include <direct.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "upscale2d.h"
#include "pc_env.h"

#define BLK 16
#define MARGIN 4
#define PATCH (BLK + 2 * MARGIN)
#define TBL_BITS 18
#define CACHE_MAGIC 0x44324654u /* "TF2D" */
#define CACHE_VER 2             /* v2 header has a 5th word (producer); v1 files (the ESRGAN bake script) are still read */
#define ALGO_VER 4              /* bump whenever enhance_block changes: the user cache of another version is ignored */
#define PRODUCER_C 1            /* blocks made by this file's algorithm (extraction step) */

typedef struct {
    uint64_t key;
    uint32_t *px;
    int n;
    uint8_t user;
} Slot; /* user: made at run time (goes to the user cache, not the baked file) */
static Slot table[1 << TBL_BITS];
static size_t cache_bytes;
static char pack_path[700], cache_path[700], user_path[700];
static int cache_n, cache_dirty, opened, baking;
unsigned pc_upscale_hits, pc_upscale_misses, pc_upscale_user_hits;
static int capturing; /* set by the game (pc_upscale_set_capture); tools that only bake capture nothing */
void pc_upscale_set_capture(int on) {
    capturing = on;
}
/* CaptureMisses=1 / PC_CAPTURE=1: every block of a background layer that the neural bake does not hold (made by the algorithm at run time) is written, with CTX pixels of context around its
   16x16 block (40x40), to <game>/data/capture/blocks_<N>x.bin: key (u64), N (u32), 40*40 ARGB. tools/bake_blocks.py runs the anime ESRGAN on these and adds the results to blocks_<N>x.hd
   under the same keys. */
#define CTX 12
#define CPAT (BLK + 2 * CTX)
static char cap_dir[700];
static FILE *cap_f;
static uint64_t cap_seen[1 << 16];
static unsigned cap_n;
static void capture_block(uint64_t key, int N, const uint32_t *src, int stride, int sw, int sh, int x0, int y0, int edge) {
    if (!cap_dir[0])
        return;
    uint32_t i = (uint32_t)(key >> 48) & 0xffff;
    for (int probe = 0; probe < 4096; probe++, i = (i + 1) & 0xffff) {
        if (cap_seen[i] == key)
            return;
        if (!cap_seen[i]) {
            cap_seen[i] = key;
            break;
        }
    }
    if (!cap_f) {
        char path[760];
        snprintf(path, sizeof path, "%s/blocks_%dx.bin", cap_dir, N);
        _mkdir(cap_dir);
        cap_f = fopen(path, "ab");
        if (!cap_f)
            return;
    }
    uint32_t patch[CPAT * CPAT];
    for (int y = 0; y < CPAT; y++) {
        int sy = y0 + y - CTX, row_ok = 1;
        if (edge != 2) {
            if (sy < 0 || sy >= sh) {
                if (edge == 1)
                    row_ok = 0;
                else
                    sy = sy < 0 ? 0 : sh - 1;
            }
        }
        for (int x = 0; x < CPAT; x++) {
            int sx = x0 + x - CTX;
            uint32_t c = 0;
            if (edge == 2)
                c = src[sy * stride + sx];
            else if (row_ok) {
                if (sx < 0 || sx >= sw) {
                    if (edge == 0)
                        c = src[sy * stride + (sx < 0 ? 0 : sw - 1)];
                } else
                    c = src[sy * stride + sx];
            }
            patch[y * CPAT + x] = c;
        }
    }
    uint32_t nn = (uint32_t)N;
    fwrite(&key, 8, 1, cap_f);
    fwrite(&nn, 4, 1, cap_f);
    fwrite(patch, 4, CPAT * CPAT, cap_f);
    if (++cap_n % 256 == 0)
        fflush(cap_f);
}

static uint64_t hash_patch(const uint32_t *p, int n, int scale) {
    uint64_t h = 0x9e3779b97f4a7c15ull ^ (uint64_t)scale;
    for (int i = 0; i < n; i++) {
        h ^= p[i];
        h *= 0xff51afd7ed558ccdull;
        h ^= h >> 32;
    }
    return h ? h : 1;
}

static int insert_slot(uint64_t key, uint32_t *px, int n, int user) {
    uint32_t i = (uint32_t)(key >> (64 - TBL_BITS));
    for (int probe = 0; probe < 64; probe++, i = (i + 1) & ((1 << TBL_BITS) - 1))
        if (!table[i].key) {
            table[i].key = key;
            table[i].px = px;
            table[i].n = n;
            table[i].user = (uint8_t)user;
            cache_bytes += (size_t)BLK * n * BLK * n * 4;
            return 1;
        }
    return 0;
}

static void flush_cache(void) {
    for (int i = 0; i < (1 << TBL_BITS); i++) {
        free(table[i].px);
        table[i].px = 0;
        table[i].key = 0;
    }
    cache_bytes = 0;
}

/* starts a (re)bake: the old content is dropped and everything made from now on is written to the baked file instead of the user cache */
void pc_upscale_clear(void) {
    flush_cache();
    cache_dirty = 1;
    baking = 1;
}

/* three files per scale in <game>/data/hd2d, in order of preference (the first file that has a block wins):
   blocks_<N>x.pack.hd = the neural pack made by the Python bake tools; this program only reads it
   blocks_<N>x.hd      = blocks made by the algorithm below during the extraction step; never extended while playing
   blocks_<N>x.user.hd = blocks the game had to make at run time (only valid for the same ALGO_VER, so an algorithm change cannot leave stale blocks
                         behind) */
static int load_file(const char *path, int N, int user, int want_algo) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    uint32_t h[5] = {0};
    size_t blk = (size_t)BLK * N * BLK * N * 4;
    int ok = 0;
    if (fread(h, 4, 4, f) == 4 && h[0] == CACHE_MAGIC && (h[1] == 1 || h[1] == 2) && (int)h[2] == N &&
        (h[1] == 1 || fread(&h[4], 4, 1, f) == 1)) {
        if (!want_algo || h[4] == ALGO_VER) {
            ok = 1;
            for (uint32_t i = 0; i < h[3]; i++) {
                uint64_t key;
                uint32_t *px = (uint32_t *)malloc(blk);
                if (!px || fread(&key, 8, 1, f) != 1 || fread(px, 1, blk, f) != blk) {
                    free(px);
                    break;
                }
                int dup = 0;
                uint32_t k = (uint32_t)(key >> (64 - TBL_BITS)); /* the baked entry wins over a run time one */
                for (int probe = 0; probe < 64; probe++, k = (k + 1) & ((1 << TBL_BITS) - 1)) {
                    if (table[k].key == key) {
                        dup = 1;
                        break;
                    }
                    if (!table[k].key)
                        break;
                }
                if (dup || !insert_slot(key, px, N, user))
                    free(px);
            }
        }
    }
    fclose(f);
    return ok;
}
int pc_upscale_prepared(const char *game_dir, int N) {
    static const char *kinds[2] = {"pack.hd", "hd"};
    for (int k = 0; k < 2; k++) {
        char path[700];
        snprintf(path, sizeof path, "%s/data/hd2d/blocks_%dx.%s", game_dir, N, kinds[k]);
        FILE *f = fopen(path, "rb");
        if (f) {
            fclose(f);
            return 1;
        }
    }
    return 0;
}
static void load_files(int N) {
    load_file(pack_path, N, 0, 0);
    load_file(cache_path, N, 0, 0);
    load_file(user_path, N, 1, 1);
}
void pc_upscale_open(const char *game_dir, int N) {
    if (opened && cache_n == N)
        return;
    if (opened && cache_n != N) {
        pc_upscale_save();
        flush_cache();
    }
    opened = 1;
    cache_n = N;
    baking = 0;
    if (capturing)
        snprintf(cap_dir, sizeof cap_dir, "%s/data/capture", game_dir);
    snprintf(pack_path, sizeof pack_path, "%s/data/hd2d/blocks_%dx.pack.hd", game_dir, N);
    snprintf(cache_path, sizeof cache_path, "%s/data/hd2d/blocks_%dx.hd", game_dir, N);
    snprintf(user_path, sizeof user_path, "%s/data/hd2d/blocks_%dx.user.hd", game_dir, N);
    load_files(N);
}

static void write_file(const char *path, int user_only, int producer) {
    char dir[700];
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        _mkdir(dir);
    }
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    uint32_t cnt = 0;
    for (int i = 0; i < (1 << TBL_BITS); i++)
        if (table[i].key && table[i].n == cache_n && (!user_only || table[i].user))
            cnt++;
    uint32_t h[5] = {CACHE_MAGIC, CACHE_VER, (uint32_t)cache_n, cnt, user_only ? ALGO_VER : (uint32_t)producer};
    size_t blk = (size_t)BLK * cache_n * BLK * cache_n * 4;
    fwrite(h, 4, 5, f);
    for (int i = 0; i < (1 << TBL_BITS); i++)
        if (table[i].key && table[i].n == cache_n && (!user_only || table[i].user)) {
            fwrite(&table[i].key, 8, 1, f);
            fwrite(table[i].px, 1, blk, f);
        }
    fclose(f);
}

void pc_upscale_save(void) {
    if (cap_f)
        fflush(cap_f);
    if (pc_env->perf)
        fprintf(stderr, "[perf] 2D block cache: %u hits (%u from the run time cache, not the neural bake), %u misses\n", pc_upscale_hits,
                pc_upscale_user_hits, pc_upscale_misses);
    if (!cache_dirty || !cache_path[0])
        return;
    if (baking)
        write_file(cache_path, 0, PRODUCER_C);
    else
        write_file(user_path, 1, 0);
    cache_dirty = 0;
}

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

/* patch: PATCH x PATCH ARGB (alpha 0 or 255 from the layer renderer) -> BLK*N x BLK*N ARGB */
static uint32_t *enhance_block(const uint32_t *patch, int N) {
    const int n = PATCH * PATCH, P = PATCH, H = P * N;
    float *src = (float *)malloc((size_t)n * 4 * sizeof(float));
    int any_alpha = 0;
    for (int i = 0; i < n; i++) {
        uint32_t c = patch[i];
        float a = (c >> 24) / 255.0f;
        if (a < 1)
            any_alpha = 1;
        src[i * 4] = ((c >> 16) & 255) * a;
        src[i * 4 + 1] = ((c >> 8) & 255) * a;
        src[i * 4 + 2] = (c & 255) * a;
        src[i * 4 + 3] = a * 255.0f;
    }
    float *sdfhi = 0;
    if (any_alpha) {
        /* Sprites and cut-outs: the silhouette is rebuilt from a signed distance field of the binary mask (distance in DS pixels to the contour, interpolated smoothly),
           so staircase edges become curves instead of bigger stairs; the colours are bled into the transparent pixels first and enhanced as an opaque image. */
        uint8_t m[PATCH * PATCH];
        float *sd = (float *)malloc((size_t)n * sizeof(float));
        for (int i = 0; i < n; i++)
            m[i] = src[i * 4 + 3] >= 127.5f;
        for (int y = 0; y < P; y++)
            for (int x = 0; x < P; x++) {
                int self = m[y * P + x];
                float best = 4.0f;
                for (int dy = -4; dy <= 4; dy++)
                    for (int dx = -4; dx <= 4; dx++) {
                        int ny = y + dy, nx = x + dx;
                        if (ny < 0 || ny >= P || nx < 0 || nx >= P || m[ny * P + nx] == self)
                            continue;
                        float d = sqrtf((float)(dx * dx + dy * dy));
                        if (d < best)
                            best = d;
                    }
                sd[y * P + x] = (self ? 1.0f : -1.0f) * (best - 0.5f);
            }
        sdfhi = img_upsample(sd, P, P, 1, N, 0);
        free(sd);
        float *col = (float *)malloc((size_t)n * 3 * sizeof(float));
        uint8_t have[PATCH * PATCH];
        for (int i = 0; i < n; i++) {
            float a = src[i * 4 + 3] / 255.0f;
            have[i] = m[i];
            for (int k = 0; k < 3; k++)
                col[i * 3 + k] = m[i] && a > 0 ? src[i * 4 + k] / a : 0;
        }
        for (int r = 1; r <= 4; r++) { /* bleed outwards, one ring at a time */
            uint8_t add[PATCH * PATCH];
            float nc[PATCH * PATCH * 3];
            memset(add, 0, sizeof add);
            for (int y = 0; y < P; y++)
                for (int x = 0; x < P; x++) {
                    if (have[y * P + x])
                        continue;
                    float s3[3] = {0, 0, 0};
                    int cnt = 0;
                    for (int dy = -1; dy <= 1; dy++)
                        for (int dx = -1; dx <= 1; dx++) {
                            int ny = y + dy, nx = x + dx;
                            if (ny < 0 || ny >= P || nx < 0 || nx >= P || !have[ny * P + nx])
                                continue;
                            for (int k = 0; k < 3; k++)
                                s3[k] += col[(ny * P + nx) * 3 + k];
                            cnt++;
                        }
                    if (cnt) {
                        add[y * P + x] = 1;
                        for (int k = 0; k < 3; k++)
                            nc[(y * P + x) * 3 + k] = s3[k] / cnt;
                    }
                }
            for (int i = 0; i < n; i++)
                if (add[i]) {
                    have[i] = 1;
                    for (int k = 0; k < 3; k++)
                        col[i * 3 + k] = nc[i * 3 + k];
                }
        }
        for (int i = 0; i < n; i++) {
            for (int k = 0; k < 3; k++)
                src[i * 4 + k] = col[i * 3 + k];
            src[i * 4 + 3] = 255.0f;
        }
        free(col);
    }
    { /* the same two edge-preserving passes the texture remaster uses: they remove the 15 bit palette dithering and the quantisation noise, not the edges */
        float *rgb = (float *)malloc((size_t)n * 3 * sizeof(float)), *d1 = (float *)malloc((size_t)n * 3 * sizeof(float)),
              *d2 = (float *)malloc((size_t)n * 3 * sizeof(float));
        for (int i = 0; i < n; i++)
            for (int k = 0; k < 3; k++)
                rgb[i * 3 + k] = src[i * 4 + k];
        img_bilateral(rgb, P, P, 0, 20.0f, d1);
        img_bilateral(d1, P, P, 0, 14.0f, d2);
        for (int i = 0; i < n; i++)
            for (int k = 0; k < 3; k++)
                src[i * 4 + k] = d2[i * 3 + k];
        free(rgb);
        free(d1);
        free(d2);
    }
    float *hr = img_upsample(src, P, P, 4, N, 0), *lo = (float *)malloc((size_t)n * 4 * sizeof(float));
    for (int it = 0; it < 2; it++) { /* iterative back-projection */
        for (int y = 0; y < P; y++)
            for (int x = 0; x < P; x++)
                for (int k = 0; k < 4; k++) {
                    float s = 0;
                    for (int dy = 0; dy < N; dy++)
                        for (int dx = 0; dx < N; dx++)
                            s += hr[((y * N + dy) * H + x * N + dx) * 4 + k];
                    lo[(y * P + x) * 4 + k] = src[(y * P + x) * 4 + k] - s / (N * N);
                }
        float *corr = img_upsample(lo, P, P, 4, N, 0);
        for (int i = 0; i < H * H * 4; i++)
            hr[i] += corr[i];
        free(corr);
    }
    img_dir_smooth(hr, H, H, 4, 1.0f, N, 0); /* straight edges (the staircases of the 1 pixel art) become clean lines */
    uint32_t *out = (uint32_t *)malloc((size_t)BLK * N * BLK * N * 4);
    for (int Y = 0; Y < BLK * N; Y++)
        for (int X = 0; X < BLK * N; X++) {
            int hx = X + MARGIN * N, hy = Y + MARGIN * N, sx = hx / N, sy = hy / N;
            float v[4];
            for (int k = 0; k < 4; k++) {
                float mn = 1e9f, mx = -1e9f;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        float t = src[((sy + dy) * P + sx + dx) * 4 + k];
                        if (t < mn)
                            mn = t;
                        if (t > mx)
                            mx = t;
                    }
                v[k] = clampf(hr[(hy * H + hx) * 4 + k], mn, mx);
            }
            if (!any_alpha) {
                out[Y * BLK * N + X] = 0xff000000u | ((uint32_t)clampf(v[0] + 0.5f, 0, 255) << 16) |
                                       ((uint32_t)clampf(v[1] + 0.5f, 0, 255) << 8) | (uint32_t)clampf(v[2] + 0.5f, 0, 255);
                continue;
            }
            float a = clampf(sdfhi[hy * H + hx] * N + 0.5f, 0, 1); /* anti-aliased silhouette from the distance field */
            if (a < 0.02f) {
                out[Y * BLK * N + X] = 0;
                continue;
            }
            out[Y * BLK * N + X] = ((uint32_t)(a * 255 + 0.5f) << 24) | ((uint32_t)clampf(v[0] + 0.5f, 0, 255) << 16) |
                                   ((uint32_t)clampf(v[1] + 0.5f, 0, 255) << 8) | (uint32_t)clampf(v[2] + 0.5f, 0, 255);
        }
    free(src);
    free(hr);
    free(lo);
    free(sdfhi);
    return out;
}

/* Enhances the sw x sh region of src (pixel (x, y) is src[y * stride + x]) into dst, which receives the region scaled by N (row stride
   dstride pixels). The 16x16 block grid starts at (gx, gy) <= 0 in region coordinates, so a scrolling background can keep its blocks
   aligned with its own map. edge: 0 = pixels outside the region repeat the border, 1 = transparent, 2 = read them from src (the caller
   guarantees a margin of 20 pixels). */
/* the PATCH x PATCH source patch of the block at (x0, y0); returns 1 if it is empty */
static int build_patch(const uint32_t *src, int stride, int sw, int sh, int x0, int y0, int edge, uint32_t *patch) {
    int empty = 1;
    for (int y = 0; y < PATCH; y++) {
        int sy = y0 + y - MARGIN;
        int csy = sy < 0 ? 0 : (sy >= sh ? sh - 1 : sy);
        for (int x = 0; x < PATCH; x++) {
            int sx = x0 + x - MARGIN;
            uint32_t c = 0;
            if (edge == 2)
                c = src[sy * stride + sx];
            else {
                int csx = sx < 0 ? 0 : (sx >= sw ? sw - 1 : sx);
                uint32_t border = src[csy * stride + csx];
                if (sy >= 0 && sy < sh && sx >= 0 && sx < sw)
                    c = border;
                else if (edge == 0 || (edge == 1 && border != 0))
                    c = border;
                else
                    c = 0;
            }
            patch[y * PATCH + x] = c;
            if (c)
                empty = 0;
        }
    }
    return empty;
}
static uint64_t block_key(const uint32_t *patch, int N, int edge) {
    uint64_t key = hash_patch(patch, PATCH * PATCH, N) ^ (edge == 1 ? 0x5350524954453033ull : 0);
    return key ? key : 1;
}
static int find_slot(uint64_t key) {
    uint32_t i = (uint32_t)(key >> (64 - TBL_BITS));
    for (int probe = 0; probe < 64; probe++, i = (i + 1) & ((1 << TBL_BITS) - 1)) {
        if (table[i].key == key)
            return (int)i;
        if (!table[i].key)
            break;
    }
    return -1;
}

/* the blocks of one frame that are not in the cache are made on all cores (a 4x block is ~4x the work of a 2x one, and a new screen can hold hundreds) */
typedef struct {
    uint64_t key;
    uint32_t patch[PATCH * PATCH];
    uint32_t *out;
} MissJob;
typedef struct {
    MissJob *jobs;
    int n, N;
    volatile LONG next;
} MissPool;
static DWORD WINAPI miss_worker(LPVOID arg) {
    MissPool *p = (MissPool *)arg;
    int i;
    while ((i = (int)InterlockedIncrement(&p->next) - 1) < p->n)
        p->jobs[i].out = enhance_block(p->jobs[i].patch, p->N);
    return 0;
}
static void make_missing(const uint32_t *src, int stride, int sw, int sh, int gx, int gy, int edge, int N) {
    int nbx = (sw - gx + BLK - 1) / BLK, nby = (sh - gy + BLK - 1) / BLK, cap = 0, n = 0;
    MissJob *jobs = 0;
    for (int by = 0; by < nby; by++)
        for (int bx = 0; bx < nbx; bx++) {
            uint32_t patch[PATCH * PATCH];
            if (build_patch(src, stride, sw, sh, gx + bx * BLK, gy + by * BLK, edge, patch))
                continue;
            uint64_t key = block_key(patch, N, edge);
            if (find_slot(key) >= 0)
                continue;
            int dup = 0;
            for (int k = 0; k < n; k++)
                if (jobs[k].key == key) {
                    dup = 1;
                    break;
                }
            if (dup)
                continue;
            if (n == cap) {
                cap = cap ? cap * 2 : 32;
                jobs = (MissJob *)realloc(jobs, (size_t)cap * sizeof *jobs);
            }
            jobs[n].key = key;
            memcpy(jobs[n].patch, patch, sizeof patch);
            jobs[n].out = 0;
            n++;
        }
    if (n >= 2) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        int nt = (int)si.dwNumberOfProcessors;
        if (nt > 8)
            nt = 8;
        if (nt > n)
            nt = n;
        MissPool pool = {jobs, n, N, 0};
        HANDLE th[8];
        int started = 0;
        for (int t = 1; t < nt; t++) {
            th[started] = CreateThread(0, 0, miss_worker, &pool, 0, 0);
            if (th[started])
                started++;
        }
        miss_worker(&pool);
        for (int t = 0; t < started; t++) {
            WaitForSingleObject(th[t], INFINITE);
            CloseHandle(th[t]);
        }
        for (int k = 0; k < n; k++) {
            pc_upscale_misses++;
            if (insert_slot(jobs[k].key, jobs[k].out, N, !baking)) {
                if (N == cache_n)
                    cache_dirty = 1;
            } else
                free(jobs[k].out);
        }
    }
    free(jobs);
}

void pc_upscale_rect(const uint32_t *src, int stride, int sw, int sh, int gx, int gy, int edge, uint32_t *dst, int dstride, int N) {
    uint32_t patch[PATCH * PATCH];
    if (cache_bytes > (1400u << 20)) {
        flush_cache();
        if (opened) {
            load_files(cache_n);
        }
    } /* only run time blocks are ever lost: the baked ones are read again */
    make_missing(src, stride, sw, sh, gx, gy, edge, N);
    int nbx = (sw - gx + BLK - 1) / BLK, nby = (sh - gy + BLK - 1) / BLK;
    for (int by = 0; by < nby; by++)
        for (int bx = 0; bx < nbx; bx++) {
            int x0 = gx + bx * BLK, y0 = gy + by * BLK;
            int empty = build_patch(src, stride, sw, sh, x0, y0, edge, patch);
            const uint32_t *px = 0;
            uint32_t *tmp = 0;
            if (!empty) {
                uint64_t key = block_key(patch, N, edge);
                uint32_t i = (uint32_t)(key >> (64 - TBL_BITS));
                int not_baked = 1;
                for (int probe = 0; probe < 64; probe++, i = (i + 1) & ((1 << TBL_BITS) - 1)) {
                    if (table[i].key == key) {
                        px = table[i].px;
                        pc_upscale_hits++;
                        if (table[i].user)
                            pc_upscale_user_hits++;
                        else
                            not_baked = 0;
                        break;
                    }
                    if (!table[i].key)
                        break;
                }
                if (not_baked && edge != 1 && !baking && cap_dir[0] && edge != 1)
                    capture_block(key, N, src, stride, sw, sh, x0, y0, edge);
                if (!px) {
                    pc_upscale_misses++;
                    uint32_t *b = enhance_block(patch, N);
                    if (insert_slot(key, b, N, !baking)) {
                        if (N == cache_n)
                            cache_dirty = 1;
                    } else
                        tmp = b;
                    px = b;
                }
            }
            int cx0 = x0 * N < 0 ? 0 : x0 * N,
                cx1 = (x0 + BLK) * N > sw * N ? sw * N : (x0 + BLK) * N; /* clipped columns, in output pixels */
            for (int yy = 0; yy < BLK * N; yy++) {
                int DY = y0 * N + yy;
                if (DY < 0 || DY >= sh * N)
                    continue;
                if (px)
                    memcpy(dst + (size_t)DY * dstride + cx0, px + (size_t)yy * BLK * N + (cx0 - x0 * N), (size_t)(cx1 - cx0) * 4);
                else
                    memset(dst + (size_t)DY * dstride + cx0, 0, (size_t)(cx1 - cx0) * 4);
            }
            free(tmp);
        }
}

/* lo: 256x192 ARGB layer (0 = transparent), hi: (256N)x(192N) */
void pc_upscale_layer(const uint32_t *lo, uint32_t *hi, int N) {
    pc_upscale_rect(lo, 256, 256, 192, 0, 0, 0, hi, 256 * N, N);
}

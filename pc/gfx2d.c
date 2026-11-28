/* Software renderer for the DS 2D engines (engine A = main, engine B = sub): up to four backgrounds (text, rotation/scaling,
   extended/bitmap), sprites (normal, rotated/scaled, 1D/2D tile mapping), forced blank, VRAM display mode, master brightness.
   It reads the same registers / VRAM / palette / OAM the game writes, once per frame, and paints layers back to front:
   for priority 3..0: backgrounds 3..0, then sprites (lower OAM index on top).
   Not implemented yet: windows, colour blending, mosaic, extended (per-tile) palettes, window/bitmap sprites, the 3D layer. */
#include "gfx_internal.h"
#include "pc_gx.h"
#include "pc_util.h"
#include "upscale2d.h"
#include "pc_layout.h"
#include "sprite_override.h"
#include <pthread.h>
#include "textrun.h"
#include <string.h>
#include <time.h>
#include <direct.h>
#include <stdlib.h>
#include <stdio.h>

static uint16_t pal16(const Engine *e, uint32_t index) {
    return (uint16_t)(e->pal[index * 2] | (e->pal[index * 2 + 1] << 8));
}
uint32_t r32(const Engine *e, uint32_t off) {
    return pc_io_reg32(e->reg_base + off);
}
uint16_t r16(const Engine *e, uint32_t off) {
    return (uint16_t)(r32(e, off & ~3u) >> ((off & 2) * 8));
}
uint8_t vram8(uint32_t a) {
    return *pc_vram_ptr(a);
}
static uint16_t vram16(uint32_t a) {
    return (uint16_t)(vram8(a) | (vram8(a + 1) << 8));
}

/* ---- backgrounds ---------------------------------------------------------------------------------------------------------- */
/* draws the rectangle [x0, x1) x [y0, y1) of the screen (it may reach outside it: the layer wraps) into out, whose pixel (0, 0) is the screen origin */
static void draw_text_bg_r(Engine *e, int bg, uint32_t dispcnt, uint32_t *out, int stride, int x0, int x1, int y0, int y1) {
    uint16_t cnt = r16(e, 8 + 2 * bg);
    uint32_t screen = e->bg_vram + (e->is_a ? ((dispcnt >> 27) & 7) * 0x10000 : 0) + ((cnt >> 8) & 31) * 0x800;
    uint32_t chars = e->bg_vram + (e->is_a ? ((dispcnt >> 24) & 7) * 0x10000 : 0) + ((cnt >> 2) & 15) * 0x4000;
    int color256 = (cnt >> 7) & 1, size = (cnt >> 14) & 3;
    uint32_t w = (size & 1) ? 512 : 256, h = (size & 2) ? 512 : 256;
    uint32_t scroll = r32(e, 0x10 + 4 * bg);
    uint32_t hofs = scroll & 0x1ff, vofs = (scroll >> 16) & 0x1ff;
    uint32_t pal_cache[256];
    for (int i = 0; i < 256; i++)
        pal_cache[i] = pc_rgb555(pal16(e, i)); /* the 16 colour case adds the bank below */
    for (int y = y0; y < y1; y++) {
        uint32_t py = (uint32_t)(y + (int)vofs) & (h - 1);
        uint32_t cell = 0xffffffffu, ent = 0, ty = 0;
        const uint8_t *row = 0; /* the map entry and the tile row only change every 8 pixels */
        for (int x = x0; x < x1; x++) {
            uint32_t px = (uint32_t)(x + (int)hofs) & (w - 1);
            if ((px >> 3) != cell) {
                cell = px >> 3;
                uint32_t blk = ((px >> 8) & 1) + (size == 3 ? 2 * ((py >> 8) & 1) : (size == 2 ? ((py >> 8) & 1) : 0));
                if (size == 1)
                    blk = (px >> 8) & 1;
                ent = vram16(screen + blk * 0x800 + (((py & 255) >> 3) * 32 + ((px & 255) >> 3)) * 2);
                ty = py & 7;
                if (ent & 0x800)
                    ty = 7 - ty;
                uint32_t tile = ent & 0x3ff;
                row = pc_vram_ptr(color256 ? chars + tile * 64 + ty * 8 : chars + tile * 32 + ty * 4);
            }
            uint32_t tx = px & 7;
            if (ent & 0x400)
                tx = 7 - tx;
            if (color256) {
                uint32_t idx = row[tx];
                if (!idx)
                    continue;
                out[y * stride + x] = pal_cache[idx];
            } else {
                uint8_t b = row[tx >> 1];
                uint32_t idx = (tx & 1) ? b >> 4 : b & 15;
                if (!idx)
                    continue;
                out[y * stride + x] = pc_rgb555(pal16(e, (ent >> 12) * 16 + idx));
            }
        }
    }
}

static void draw_text_bg(Engine *e, int bg, uint32_t dispcnt) {
    draw_text_bg_r(e, bg, dispcnt, e->out, W, 0, W, 0, H);
}

static void draw_affine_bg(Engine *e, int bg, uint32_t dispcnt, int ext) {
    uint16_t cnt = r16(e, 8 + 2 * bg);
    uint32_t base = 0x20 + (bg - 2) * 0x10;
    int32_t pa = (int16_t)r16(e, base), pb = (int16_t)r16(e, base + 2), pc = (int16_t)r16(e, base + 4), pd = (int16_t)r16(e, base + 6);
    int32_t x0 = (int32_t)(r32(e, base + 8) << 4) >> 4, y0 = (int32_t)(r32(e, base + 12) << 4) >> 4;
    int wrap = (cnt >> 13) & 1, size = (cnt >> 14) & 3;
    uint32_t screen = e->bg_vram + (e->is_a ? ((dispcnt >> 27) & 7) * 0x10000 : 0) + ((cnt >> 8) & 31) * 0x800;
    uint32_t chars = e->bg_vram + (e->is_a ? ((dispcnt >> 24) & 7) * 0x10000 : 0) + ((cnt >> 2) & 15) * 0x4000;
    int bitmap = ext && (cnt & 0x80), direct = bitmap && (cnt & 4);
    uint32_t sw, sh;
    if (bitmap) {
        static const uint32_t bw[4] = {128, 256, 512, 512}, bh[4] = {128, 256, 256, 512};
        sw = bw[size];
        sh = bh[size];
        screen = e->bg_vram + ((cnt >> 8) & 31) * 0x4000;
    } else {
        sw = sh = 128u << size;
    }
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int32_t sx = (x0 + pa * x + pb * y) >> 8, sy = (y0 + pc * x + pd * y) >> 8;
            if (wrap) {
                sx &= sw - 1;
                sy &= sh - 1;
            } else if (sx < 0 || sy < 0 || sx >= (int32_t)sw || sy >= (int32_t)sh)
                continue;
            uint32_t color;
            if (bitmap) {
                if (direct) {
                    uint16_t c = vram16(screen + (sy * sw + sx) * 2);
                    if (!(c & 0x8000))
                        continue;
                    e->out[y * W + x] = pc_rgb555(c);
                    continue;
                }
                uint32_t idx = vram8(screen + sy * sw + sx);
                if (!idx)
                    continue;
                color = idx;
            } else if (ext) { /* 16-bit tile map entries, 256 colours */
                uint16_t ent = vram16(screen + ((sy >> 3) * (sw >> 3) + (sx >> 3)) * 2);
                uint32_t tx = sx & 7, ty = sy & 7;
                if (ent & 0x400)
                    tx = 7 - tx;
                if (ent & 0x800)
                    ty = 7 - ty;
                uint32_t idx = vram8(chars + (ent & 0x3ff) * 64 + ty * 8 + tx);
                if (!idx)
                    continue;
                color = idx;
            } else { /* 8-bit tile map, 256 colours */
                uint32_t tile = vram8(screen + (sy >> 3) * (sw >> 3) + (sx >> 3));
                uint32_t idx = vram8(chars + tile * 64 + (sy & 7) * 8 + (sx & 7));
                if (!idx)
                    continue;
                color = idx;
            }
            e->out[y * W + x] = pc_rgb555(pal16(e, color));
        }
    }
}

/* ---- sprites -------------------------------------------------------------------------------------------------------------- */
static const uint8_t obj_w[3][4] = {{8, 16, 32, 64}, {16, 32, 32, 64}, {8, 8, 16, 32}};
static const uint8_t obj_h[3][4] = {{8, 16, 32, 64}, {8, 8, 16, 32}, {16, 32, 32, 64}};

/* loc == 0: draws the sprite on the screen (e->out); loc != 0: draws it alone into loc (stride = its width, no clipping, flips applied);
   info (5 ints) receives x, y, width, height, affine, with width 0 for a sprite that is not drawn; with info and no loc nothing is drawn */
static int spr_xlimit = 256, spr_xoff_ds,
           spr_w_ds =
               256; /* widescreen: sprites may sit in the side areas (OAM x is 9 bit: up to 256 + the side width counts as positive) */
static void draw_sprite_ex(Engine *e, int i, uint32_t dispcnt, uint32_t *loc, int *info) {
    if (info)
        info[2] = 0;
    const uint8_t *o = e->oam + i * 8;
    uint32_t a0 = o[0] | (o[1] << 8), a1 = o[2] | (o[3] << 8), a2 = o[4] | (o[5] << 8);
    int affine = (a0 >> 8) & 1, dbl = (a0 >> 9) & 1;
    if (!affine && dbl)
        return; /* disabled */
    int mode = (a0 >> 10) & 3, shape = (a0 >> 14) & 3, size = (a1 >> 14) & 3;
    if (shape == 3 || mode == 2)
        return; /* window sprites: not implemented */
    int w = obj_w[shape][size], h = obj_h[shape][size];
    int bw = affine && dbl ? w * 2 : w, bh = affine && dbl ? h * 2 : h;
    int sx = a1 & 0x1ff;
    if (sx >= spr_xlimit)
        sx -= 512;
    int sy = a0 & 255;
    int color256 = (a0 >> 13) & 1, one_d = (dispcnt >> 4) & 1;
    uint32_t tile = a2 & 0x3ff, palbank = (a2 >> 12) & 15;
    uint32_t shift = e->is_a ? (dispcnt >> 20) & 3 : (dispcnt >> 20) & 3;
    if (info) {
        info[0] = sx;
        info[1] = sy;
        info[2] = bw;
        info[3] = bh;
        info[4] = affine;
        if (!loc)
            return;
    }
    int32_t pa = 256, pb = 0, pc = 0, pd = 256;
    if (affine) {
        const uint8_t *g = e->oam + ((a1 >> 9) & 31) * 32;
        pa = (int16_t)(g[6] | (g[7] << 8));
        pb = (int16_t)(g[14] | (g[15] << 8));
        pc = (int16_t)(g[22] | (g[23] << 8));
        pd = (int16_t)(g[30] | (g[31] << 8));
    }
    for (int py = 0; py < bh; py++) {
        int y = loc ? py : (sy + py) & 255;
        if (!loc && y >= H)
            continue;
        for (int px = 0; px < bw; px++) {
            int x = loc ? px : sx + px + spr_xoff_ds;
            if (!loc && (x < 0 || x >= spr_w_ds))
                continue;
            int tx, ty;
            if (affine) {
                int cx = px - bw / 2, cy = py - bh / 2;
                tx = ((pa * cx + pb * cy) >> 8) + w / 2;
                ty = ((pc * cx + pd * cy) >> 8) + h / 2;
                if (tx < 0 || ty < 0 || tx >= w || ty >= h)
                    continue;
            } else {
                tx = (a1 & 0x1000) ? w - 1 - px : px;
                ty = (a1 & 0x2000) ? h - 1 - py : py;
            }
            if (mode ==
                3) { /* bitmap sprite: RGB555 texels (bit 15 = drawn) straight from the OBJ VRAM; DISPCNT bit 5: 256 wide sheet (2D), bit 6: 1D, bit 22: 1D boundary */
                uint32_t sheet = (dispcnt & 0x20) ? 256 : 128, off;
                if (dispcnt & 0x40)
                    off = (a2 & 0x3ff) * ((dispcnt & 0x400000) ? 256 : 128) + ((uint32_t)ty * w + tx) * 2;
                else
                    off = (((a2 & 0x3ff) / (sheet / 8)) * 8 + ty) * sheet * 2 + (((a2 & 0x3ff) % (sheet / 8)) * 8 + tx) * 2;
                uint32_t bc = vram8(e->obj_vram + off) | (vram8(e->obj_vram + off + 1) << 8);
                if (!(bc & 0x8000))
                    continue;
                if (loc)
                    loc[y * bw + x] = pc_rgb555((uint16_t)bc);
                else
                    e->out[y * spr_w_ds + x] = pc_rgb555((uint16_t)bc);
                continue;
            }
            uint32_t wt = w >> 3, tix = tx >> 3, tiy = ty >> 3, unit;
            if (one_d)
                unit = (tile << shift) + (tiy * wt + tix) * (color256 ? 2 : 1);
            else
                unit = tile + tiy * 32 + tix * (color256 ? 2 : 1);
            uint32_t addr = e->obj_vram + unit * 32;
            uint32_t idx, color;
            if (color256) {
                idx = vram8(addr + (ty & 7) * 8 + (tx & 7));
                color = idx;
            } else {
                uint8_t b = vram8(addr + (ty & 7) * 4 + ((tx & 7) >> 1));
                idx = (tx & 1) ? b >> 4 : b & 15;
                color = palbank * 16 + idx;
            }
            if (!idx)
                continue;
            if (loc)
                loc[y * bw + x] = pc_rgb555(pal16(e, 256 + color));
            else
                e->out[y * spr_w_ds + x] = pc_rgb555(pal16(e, 256 + color));
        }
    }
}
static void draw_sprite(Engine *e, int i, uint32_t dispcnt) {
    draw_sprite_ex(e, i, dispcnt, 0, 0);
}

static int sprite_priority(const Engine *e, int i) {
    return (e->oam[i * 8 + 5] >> 2) & 3;
}

/* ---- compositing: every layer is drawn at the DS resolution, rebuilt at N times the size (upscale2d.c) and merged back to front ---- */
static uint8_t top_id[MAXW * H * MAXN * MAXN],
    below_id[MAXW * H * MAXN * MAXN]; /* per pixel: layer on top (0-3 BG, 4 OBJ, 5 backdrop) and the one beneath it */
static uint32_t below_col[MAXW * H * MAXN * MAXN], layer_lo[W * H];
static int need_below; /* only the alpha blend of a screen (BLDCNT mode 1) reads what lay below the top layer */

/* a 256N-wide layer centred in an ow-wide output (the widescreen scene); the 3D layer is already ow wide */
static const uint32_t *widen(const uint32_t *src, int N, int ow) {
    static uint32_t wbuf[MAXW * H * MAXN * MAXN];
    int sw = W * N;
    if (ow == sw)
        return src;
    int x0 = (ow - sw) / 2, hh = H * N, covered = 0, samples = 0, left = 0, right = 0, rows = 0;
    for (int y = 0; y < hh; y += 7) {
        rows++;
        if (src[(size_t)y * sw])
            left++;
        if (src[(size_t)y * sw + sw - 1])
            right++;
        for (int x = 0; x < sw; x += 7) {
            samples++;
            if (src[(size_t)y * sw + x])
                covered++;
        }
    }
    /* a layer that reaches both screen edges over a good part of its height (sky, backdrop, far hills) continues mirrored into the side areas,
       row by row where its edge pixel is opaque; sparse layers (HUD, text boxes) stay centred */
    int scenery = covered * 4 >= samples && left * 4 >= rows && right * 4 >= rows;
    if (pc_env->widedbg) {
        static int n;
        if (n++ < 12)
            fprintf(stderr, "[wide] layer coverage %d/%d edges %d %d of %d scenery %d\n", covered, samples, left, right, rows, scenery);
    }
    for (int y = 0; y < hh; y++) {
        uint32_t *row = wbuf + (size_t)y * ow;
        const uint32_t *s = src + (size_t)y * sw;
        memcpy(row + x0, s, (size_t)sw * 4);
        int le = scenery && s[0], re = scenery && s[sw - 1];
        for (int k = 0; k < x0; k++) {
            row[x0 - 1 - k] = le ? s[k % sw] : 0;
            row[x0 + sw + k] = re ? s[sw - 1 - (k % sw)] : 0;
        }
    }
    return wbuf;
}

static void layer_merge(Engine *e, uint32_t *real, const uint32_t *layer, int np, int id) {
    uint32_t bld = r32(e, 0x50), bldy = r32(e, 0x54);
    uint32_t first = bld & 0x3f;
    int mode = (bld >> 6) & 3;
    int evy = bldy & 31;
    if (evy > 16)
        evy = 16;
    int blend_bg = !((first >> id) & 1) && (mode == 2 || mode == 3);

    for (int i = 0; i < np; i++) {
        if (!(i & 3) && i + 4 <= np && !((layer[i] | layer[i + 1] | layer[i + 2] | layer[i + 3]) >> 24)) {
            i += 3;
            continue;
        } /* sparse layers: four empty pixels at a time */
        uint32_t c = layer[i], a = c >> 24;
        if (!a)
            continue;
        if (need_below) {
            below_col[i] = real[i];
            below_id[i] = top_id[i];
        }
        if (a == 255)
            real[i] = c;
        else {
            uint32_t d = real[i]; /* anti-aliased edge */
            if (blend_bg && ((first >> top_id[i]) & 1)) {
                uint32_t dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
                if (mode == 2) {
                    dr += (255 - dr) * evy / 16;
                    dg += (255 - dg) * evy / 16;
                    db += (255 - db) * evy / 16;
                } else if (mode == 3) {
                    dr -= dr * evy / 16;
                    dg -= dg * evy / 16;
                    db -= db * evy / 16;
                }
                d = 0xff000000u | (dr << 16) | (dg << 8) | db;
            }
            uint32_t r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * (255 - a)) / 255,
                     g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * (255 - a)) / 255, b = ((c & 255) * a + (d & 255) * (255 - a)) / 255;
            real[i] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
        top_id[i] = (uint8_t)id;
    }
}
/* the enhanced version of layer_lo; layers that did not change since the last frame (menus, HUD, backgrounds) are reused as they are */
static const uint32_t *upscaled(const Engine *e, int slot, int N) {
    static uint32_t *prev_lo[2][20], *prev_hi[2][20];
    static int prev_n[2][20];
    int en = e->is_a ? 0 : 1;
    pc_upscale_set_capture(pc_capture());
    pc_upscale_open(pc_game_dir, N);
    if (!prev_lo[en][slot]) {
        prev_lo[en][slot] = (uint32_t *)malloc(sizeof layer_lo);
        prev_hi[en][slot] = (uint32_t *)malloc((size_t)W * H * N * N * 4 * 1);
        prev_n[en][slot] = 0;
    }
    if (prev_n[en][slot] != N) {
        free(prev_hi[en][slot]);
        prev_hi[en][slot] = (uint32_t *)malloc((size_t)W * H * N * N * 4);
        prev_n[en][slot] = 0;
    }
    if (!prev_n[en][slot] || memcmp(prev_lo[en][slot], layer_lo, sizeof layer_lo)) {
        pc_upscale_layer(layer_lo, prev_hi[en][slot], N);
        memcpy(prev_lo[en][slot], layer_lo, sizeof layer_lo);
        prev_n[en][slot] = N;
    }
    return prev_hi[en][slot];
}

/* text backgrounds: drawn with a 20 pixel margin and enhanced on a block grid that follows the scroll, so the blocks are those of the map
   itself (the same blocks for every scroll position, which also lets the extraction step prepare them) */
enum { MG = 20, LW = W + 2 * MG, LH = H + 2 * MG };

static const uint32_t *upscaled_text(Engine *e, int slot, int N, int bg, uint32_t dispcnt) {
    static uint32_t big[LW * LH], *prev_big[2][20], *prev_hi[2][20];
    static int prev_n[2][20], prev_g[2][20][2];
    int en = e->is_a ? 0 : 1;
    uint32_t scroll = r32(e, 0x10 + 4 * bg);
    int gx = -(int)(scroll & 15), gy = -(int)((scroll >> 16) & 15);
    memset(big, 0, sizeof big);
    draw_text_bg_r(e, bg, dispcnt, big + MG * LW + MG, LW, -MG, W + MG, -MG, H + MG);
    if (!prev_big[en][slot]) {
        prev_big[en][slot] = (uint32_t *)malloc(sizeof big);
        prev_hi[en][slot] = (uint32_t *)malloc((size_t)W * H * MAXN * MAXN * 4);
        prev_n[en][slot] = 0;
    }
    if (!prev_n[en][slot] || prev_n[en][slot] != N || prev_g[en][slot][0] != gx || prev_g[en][slot][1] != gy ||
        memcmp(prev_big[en][slot], big, sizeof big)) {
        unsigned h0 = pc_upscale_hits, m0 = pc_upscale_misses;
        pc_upscale_rect(big + MG * LW + MG, LW, W, H, gx, gy, 2, prev_hi[en][slot], W * N, N);
        if (pc_env->perf) {
            static int nlog;
            if (nlog++ < 24)
                fprintf(stderr, "[perf] engine %c bg%d cnt %04x scroll %08x: %u hits %u misses\n", e->is_a ? 'A' : 'B', bg,
                        r16(e, 8 + 2 * bg), r32(e, 0x10 + 4 * bg), pc_upscale_hits - h0, pc_upscale_misses - m0);
        }
        memcpy(prev_big[en][slot], big, sizeof big);
        prev_n[en][slot] = N;
        prev_g[en][slot][0] = gx;
        prev_g[en][slot][1] = gy;
    }
    return prev_hi[en][slot];
}

/* the enhanced image of one sprite, memoized by the hash of its pixels (the block cache underneath does the work on a miss) */
static const uint32_t *sprite_hd(const uint32_t *loc, int bw, int bh, int N) {
    static struct {
        uint64_t key;
        uint32_t *px;
    } memo[1024];
    static unsigned victim; /* 2-way: a collision evicts the older of the two slots instead of thrashing one */
    uint64_t chash = 0x9e3779b97f4a7c15ull ^ ((uint64_t)bw << 8) ^
                     ((uint64_t)bh << 16); /* content hash = the name of an override file; computed once per call */
    for (int i = 0; i < bw * bh; i++) {
        chash ^= loc[i];
        chash *= 0xff51afd7ed558ccdull;
        chash ^= chash >> 32;
    }
    if (!chash)
        chash = 1;
    uint64_t h = (chash ^ ((uint64_t)N << 24)) * 0xff51afd7ed558ccdull;
    h ^= h >> 29;
    if (!h)
        h = 1;
    unsigned slot = (unsigned)(h >> 54) & ~1u;
    if (memo[slot].key == h)
        return memo[slot].px;
    if (memo[slot + 1].key == h)
        return memo[slot + 1].px;
    slot += (memo[slot].key && memo[slot + 1].key) ? (victim++ & 1) : memo[slot].key != 0;
    free(memo[slot].px);
    memo[slot].px = (uint32_t *)malloc((size_t)bw * N * bh * N * 4);
    memo[slot].key = h;

    pc_sprite_dump_if_enabled(chash, loc, bw, bh);

    if (!pc_sprite_override_get(chash, bw * N, bh * N, memo[slot].px)) {
        pc_sprite_capture(chash, loc, bw, bh);
        pc_upscale_rect(loc, bw, bw, bh, 0, 0, 1, memo[slot].px, bw * N, N);
    }
    return memo[slot].px;
}

static void layer_merge_rect(Engine *e, uint32_t *real, uint32_t *layer, int stride, int dstride, int xoff, int x0, int x1, int y0, int y1,
                             int id) { /* merges and clears a rectangle of a sparse layer */
    uint32_t bld = r32(e, 0x50), bldy = r32(e, 0x54);
    uint32_t first = bld & 0x3f;
    int mode = (bld >> 6) & 3;
    int evy = bldy & 31;
    if (evy > 16)
        evy = 16;
    int blend_bg = !((first >> id) & 1) && (mode == 2 || mode == 3);

    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            int si = y * stride + x, i = y * dstride + x + xoff;
            uint32_t c = layer[si];
            if (!c)
                continue;
            layer[si] = 0;
            uint32_t a = c >> 24;
            if (need_below) {
                below_col[i] = real[i];
                below_id[i] = top_id[i];
            }
            if (a == 255)
                real[i] = c;
            else {
                uint32_t d = real[i];
                if (blend_bg && ((first >> top_id[i]) & 1)) {
                    uint32_t dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
                    if (mode == 2) {
                        dr += (255 - dr) * evy / 16;
                        dg += (255 - dg) * evy / 16;
                        db += (255 - db) * evy / 16;
                    } else if (mode == 3) {
                        dr -= dr * evy / 16;
                        dg -= dg * evy / 16;
                        db -= db * evy / 16;
                    }
                    d = 0xff000000u | (dr << 16) | (dg << 8) | db;
                }
                uint32_t r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * (255 - a)) / 255,
                         g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * (255 - a)) / 255, b = ((c & 255) * a + (d & 255) * (255 - a)) / 255;
                real[i] = 0xff000000u | (r << 16) | (g << 8) | b;
            }
            top_id[i] = (uint8_t)id;
        }
}

/* Semi-transparent objects (OAM mode 1: the dialogue boxes are tiled with them): where the pixel below belongs to a BLDCNT second target layer the object is
   alpha blended with it by BLDALPHA (EVA for the object, EVB for what is below), whatever the first target bits say; elsewhere it is drawn normally. */
static int spr_is_semi(const Engine *e, int i) {
    return ((e->oam[i * 8 + 1] >> 2) & 3) == 1;
}
static void semi_merge_rect(Engine *e, uint32_t *real, uint32_t *layer, int stride, int dstride, int xoff, int x0, int x1, int y0, int y1,
                            int id) {
    uint32_t bld = r32(e, 0x50), alpha = r32(e, 0x52 & ~3u) >> 16, bldy = r32(e, 0x54);
    uint32_t first = bld & 0x3f, second = (bld >> 8) & 0x3f;
    int mode = (bld >> 6) & 3;
    int eva = alpha & 31, evb = (alpha >> 8) & 31;
    if (eva > 16)
        eva = 16;
    if (evb > 16)
        evb = 16;
    int evy = bldy & 31;
    if (evy > 16)
        evy = 16;
    int blend_bg = !((first >> id) & 1) && (mode == 2 || mode == 3);

    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            int si = y * stride + x, i = y * dstride + x + xoff;
            uint32_t c = layer[si];
            if (!c)
                continue;
            layer[si] = 0;
            uint32_t a = c >> 24, d = real[i], cr = (c >> 16) & 255, cg = (c >> 8) & 255, cb = c & 255;
            if (need_below) {
                below_col[i] = d;
                below_id[i] = top_id[i];
            }
            if (blend_bg && ((first >> top_id[i]) & 1)) {
                uint32_t dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
                if (mode == 2) {
                    dr += (255 - dr) * evy / 16;
                    dg += (255 - dg) * evy / 16;
                    db += (255 - db) * evy / 16;
                } else if (mode == 3) {
                    dr -= dr * evy / 16;
                    dg -= dg * evy / 16;
                    db -= db * evy / 16;
                }
                d = 0xff000000u | (dr << 16) | (dg << 8) | db;
            }
            if ((second >> top_id[i]) & 1) {
                uint32_t r = (cr * eva + ((d >> 16) & 255) * evb) / 16, gg = (cg * eva + ((d >> 8) & 255) * evb) / 16,
                         b = (cb * eva + (d & 255) * evb) / 16;
                if (r > 255)
                    r = 255;
                if (gg > 255)
                    gg = 255;
                if (b > 255)
                    b = 255;
                cr = r;
                cg = gg;
                cb = b;
            }
            if (a < 255) {
                cr = (cr * a + ((d >> 16) & 255) * (255 - a)) / 255;
                cg = (cg * a + ((d >> 8) & 255) * (255 - a)) / 255;
                cb = (cb * a + (d & 255) * (255 - a)) / 255;
            }
            real[i] = 0xff000000u | (cr << 16) | (cg << 8) | cb;
            top_id[i] = (uint8_t)id;
        }
}

double sprite_ms;
static void apply_blend(Engine *e, uint32_t *real, int np) {
    uint32_t bld = r32(e, 0x50), alpha = r32(e, 0x52 & ~3u) >> 16, bldy = r32(e, 0x54);
    uint32_t first = bld & 0x3f, second = (bld >> 8) & 0x3f;
    int mode = (bld >> 6) & 3;
    if (pc_env->trace_blend) {
        static unsigned n;
        if (n++ % 3 == 0)
            fprintf(stderr, "[blend] f%u eng %c BLDCNT %04x alpha %08x bldy %08x dispcnt %08x bgcnt %04x %04x %04x %04x mbright %08x\n",
                    pc_frame, e->is_a ? 'A' : 'B', bld & 0xffff, alpha, bldy, r32(e, 0), r16(e, 8), r16(e, 10), r16(e, 12), r16(e, 14),
                    r32(e, 0x6c));
    }
    if (!mode)
        return;
    int eva = alpha & 31, evb = (alpha >> 8) & 31;
    if (eva > 16)
        eva = 16;
    if (evb > 16)
        evb = 16;
    int evy = bldy & 31;
    if (evy > 16)
        evy = 16;
    for (int i = 0; i < np; i++) {
        if (!((first >> top_id[i]) & 1))
            continue;
        uint32_t c = real[i], r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
        if (mode == 1) {
            if (!((second >> below_id[i]) & 1))
                continue;
            uint32_t d = below_col[i];
            r = (r * eva + ((d >> 16) & 255) * evb) / 16;
            g = (g * eva + ((d >> 8) & 255) * evb) / 16;
            b = (b * eva + (d & 255) * evb) / 16;
            if (r > 255)
                r = 255;
            if (g > 255)
                g = 255;
            if (b > 255)
                b = 255;
        } else if (mode == 2) {
            r += (255 - r) * evy / 16;
            g += (255 - g) * evy / 16;
            b += (255 - b) * evy / 16;
        } else {
            r -= r * evy / 16;
            g -= g * evy / 16;
            b -= b * evy / 16;
        }
        real[i] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
}

static void expand(uint32_t *dst, const uint32_t *low, int N) {
    int DW = W * N;
    for (int y = 0; y < H; y++) {
        uint32_t *row = dst + (size_t)y * N * DW;
        for (int x = 0; x < W; x++)
            for (int k = 0; k < N; k++)
                row[x * N + k] = low[y * W + x];
        for (int k = 1; k < N; k++)
            memcpy(row + (size_t)k * DW, row, (size_t)DW * 4);
    }
}

/* draws one engine into dst, (256 N) x (192 N) pixels; N = 1 is the plain DS resolution */
uint8_t pc_ui_mask
    [342 *
     H]; /* wide engine, per DS pixel: 1 = a 2D layer / sprite is on top, 0 = the 3D scene (or backdrop): where the stylus uses which coordinate frame (layout.c) */
/* Text recovery: plain sprites of the same size that sit side by side on one row (the slices of a word) are decoded back into glyphs and redrawn with the
   original typeface (textrun.c); text_img[i] then replaces the enhanced image of sprite i. */
static const uint32_t *text_img[128];
static void text_prepass(Engine *e, uint32_t dispcnt, int N) {
    static uint32_t pool[128][64 * 32];
    struct {
        int i, sx, sy, bw, bh;
    } c[128];
    int n = 0;
    memset(text_img, 0, sizeof text_img);
    pc_textrun_begin();
    {
        static int en = -1;
        if (en < 0)
            en = pc_cfg_int("RecoverText", 1) && !pc_env->notext;
        if (!en)
            return;
    } /* RecoverText=0 / PC_NOTEXT=1: keep the per-sprite path */
    for (int i = 0; i < 128 && n < 128; i++) {
        int info[5];
        draw_sprite_ex(e, i, dispcnt, 0, info);
        if (!info[2] || info[4] || info[2] > 64 || (info[3] != 16 && info[3] != 32) || info[2] * info[3] > 64 * 32)
            continue;
        memset(pool[n], 0, sizeof pool[n]);
        draw_sprite_ex(e, i, dispcnt, pool[n], info);
        c[n].i = i;
        c[n].sx = info[0];
        c[n].sy = info[1];
        c[n].bw = info[2];
        c[n].bh = info[3];
        n++;
    }
    uint8_t used[128] = {0};
    for (int a = 0; a < n; a++) {
        if (used[a])
            continue;
        int first = a; /* leftmost sprite of its row that nothing touches on the left */
        for (int b = 0; b < n; b++)
            if (!used[b] && b != first && c[b].sy == c[first].sy && c[b].bh == c[first].bh && c[b].sx + c[b].bw == c[first].sx) {
                first = b;
                b = -1;
            }
        int run[16], cnt = 0, cur = first;
        for (;;) {
            run[cnt++] = cur;
            used[cur] = 1;
            int nx = -1;
            for (int b = 0; b < n; b++)
                if (!used[b] && c[b].sy == c[cur].sy && c[b].bh == c[cur].bh && c[b].sx == c[cur].sx + c[cur].bw) {
                    nx = b;
                    break;
                }
            if (nx < 0 || cnt == 16)
                break;
            cur = nx;
        }
        const uint32_t *spr[16], *outp[16];
        int bwv[16];
        for (int k = 0; k < cnt; k++) {
            spr[k] = pool[run[k]];
            bwv[k] = c[run[k]].bw;
        }
        if (pc_textrun_get(spr, bwv, cnt, c[run[0]].bh, N, outp))
            for (int k = 0; k < cnt; k++)
                text_img[c[run[k]].i] = outp[k];
    }
}

/* Display capture (DISPCAPCNT, 0x04000064): the boss arena shows its 3D scene on both screens by capturing the main engine's picture into a VRAM bank and showing that bank
   (display mode 2) on the other screen a frame later. The capture is written to the bank at DS resolution, and a render-resolution copy is kept next to it: the display
   path uses the copy for as long as the bank still holds what was captured. */
static uint32_t cap_hi[4][W * H * MAXN * MAXN];
int cap_ok[4];
static int cap_n[4];
static uint32_t cap_sum[4];
static uint32_t bank_sum(const uint8_t *m) {
    uint32_t s = 0;
    for (int i = 0; i < W * H * 2; i += 16)
        s = s * 31 + m[i] + (m[i + 1] << 8);
    return s;
}
void display_capture(const uint32_t *src, int ow, int N) {
    uint32_t cc = pc_io_reg32(0x04000064);
    if (!(cc & 0x80000000u))
        return;
    pc_io_set32(0x04000064, cc & 0x7fffffffu); /* the hardware clears the enable bit when the frame is done */
    int bank = (cc >> 16) & 3, off = ((cc >> 18) & 3) * 0x8000, size = (cc >> 20) & 3, cw = size == 0 ? 128 : 256,
        ch = size == 0   ? 128
             : size == 1 ? 64
             : size == 2 ? 128
                         : 192;
    uint8_t *mem = (uint8_t *)pc_vram_bank(bank);
    if (!mem)
        return;
    int only3d = (cc >> 24) & 1; /* source A: 1 = the 3D engine's own picture (no 2D layers, transparent where nothing is drawn) */
    if (only3d) {
        int sc = 1;
        const uint32_t *f = pc_gx_frame_hd(&sc);
        if (!f || sc != N)
            return;
        src = f;
        ow = pc_gx_width();
    }
    int x0 = (ow - W * N) / 2;
    if (x0 < 0)
        x0 = 0;
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++) {
            uint32_t c = src[(size_t)(y * N + N / 2) * ow + x0 + x * N + N / 2];
            if (only3d) {
                uint32_t al = c >> 24;
                c = 0xff000000u | ((((c >> 16) & 255) * al / 255) << 16) | ((((c >> 8) & 255) * al / 255) << 8) | ((c & 255) * al / 255);
            }
            size_t o = (size_t)off + ((size_t)y * cw + x) * 2;
            if (o + 1 >= 0x20000)
                continue;
            uint16_t v = (uint16_t)(0x8000 | (((c >> 16) & 255) >> 3) | ((((c >> 8) & 255) >> 3) << 5) | (((c & 255) >> 3) << 10));
            mem[o] = (uint8_t)v;
            mem[o + 1] = (uint8_t)(v >> 8);
        }
    if (cw == 256 && ch == 192 && off == 0) {
        for (int y = 0; y < H * N; y++) {
            uint32_t *d = cap_hi[bank] + (size_t)y * W * N;
            const uint32_t *sp = src + (size_t)y * ow + x0;
            if (!only3d)
                memcpy(d, sp, (size_t)W * N * 4);
            else
                for (int x = 0; x < W * N; x++) {
                    uint32_t c = sp[x], al = c >> 24;
                    d[x] = 0xff000000u | ((((c >> 16) & 255) * al / 255) << 16) | ((((c >> 8) & 255) * al / 255) << 8) |
                           ((c & 255) * al / 255);
                }
        }
        cap_ok[bank] = 1;
        cap_n[bank] = N;
        cap_sum[bank] = bank_sum(mem);
    }
}

int g_hud_only;
double pf_acc[6];
int pf_n;
static double pf_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
void render_engine(Engine *e, int N, uint32_t *dst, int ow) {
    double pf0 = pf_now();
    uint32_t dispcnt = r32(e, 0);
    int np = ow * H * N, xoff = (ow - W * N) / 2;
    if (g_hud_only && e->is_a)
        dispcnt = (dispcnt & ~0x0003ff00u & ~0x00800000u) | 0x1000u |
                  0x10000u; /* only the sprites of the main engine, on a transparent backdrop (the arena's HUD) */
    if (!e->is_a && (dispcnt & 0x1f07) == 0x0405 && ow == W * N && cap_ok[2] && cap_n[2] == N &&
        bank_sum(pc_vram_bank(2)) == cap_sum[2]) { /* the replay of a capture as a bitmap layer: the render resolution copy */
        memcpy(dst, cap_hi[2], (size_t)np * 4);
        return;
    }
    spr_xoff_ds = xoff / N;
    spr_w_ds = ow / N;
    spr_xlimit = W + spr_xoff_ds;
    int mode = e->is_a ? (dispcnt >> 16) & 3 : (dispcnt >> 16) & 1;
    if ((dispcnt & 0x80) || mode == 0) {
        for (int i = 0; i < np; i++)
            dst[i] = 0xffffffffu;
        return;
    }
    if (mode == 2) {
        const uint8_t *bank = pc_vram_bank((dispcnt >> 18) & 3);
        if (e->is_a && pc_diag() && !gfx_arena.any) {
            static unsigned nd2, lastf2;
            if (nd2 < 8 && pc_frame - lastf2 >= 240) {
                lastf2 = pc_frame;
                nd2++;
                char dp[700];
                snprintf(dp, sizeof dp, "%s/vram_mode2_f%u_bank%u.ppm", pc_game_dir, pc_frame, (dispcnt >> 18) & 3);
                static uint32_t shot[W * H]; /* what the main engine shows in VRAM display mode, as the game left it */
                for (int q = 0; q < W * H; q++)
                    shot[q] = pc_rgb555((uint16_t)(bank[q * 2] | (bank[q * 2 + 1] << 8)));
                pc_write_ppm(dp, shot, W, H);
            }
        }
        int cb = (int)((dispcnt >> 18) & 3);
        if (e->is_a && cap_ok[cb] && cap_n[cb] == N &&
            bank_sum(bank) == cap_sum[cb]) { /* the capture of the 3D scene, at the render resolution */
            int xo = (ow - W * N) / 2;
            if (xo < 0)
                xo = 0;
            for (int y = 0; y < H * N; y++) {
                uint32_t *row = dst + (size_t)y * ow;
                const uint32_t *s = cap_hi[cb] + (size_t)y * W * N;
                for (int x = 0; x < xo; x++)
                    row[x] = s[0];
                memcpy(row + xo, s, (size_t)W * N * 4);
                for (int x = xo + W * N; x < ow; x++)
                    row[x] = s[W * N - 1];
            }
            return;
        }
        for (int i = 0; i < W * H; i++)
            layer_lo[i] = pc_rgb555((uint16_t)(bank[i * 2] | (bank[i * 2 + 1] << 8)));
        expand(dst, layer_lo, N);
        return;
    }
    if (mode == 3) {
        for (int i = 0; i < np; i++)
            dst[i] = 0xff000000u;
        return;
    }
    uint32_t backdrop = g_hud_only ? 0u : pc_rgb555(pal16(e, 0));
    need_below = ((r32(e, 0x50) >> 6) & 3) == 1;
    memset(top_id, 5, (size_t)np);
    memset(below_id, 5, (size_t)np);
    for (int i = 0; i < np; i++)
        dst[i] = backdrop;
    if (((r32(e, 0x50) >> 6) & 3) == 1)
        for (int i = 0; i < np; i++)
            below_col[i] = backdrop; /* only the alpha blend reads it where nothing was drawn */
    double pf1 = pf_now();
    pf_acc[0] += pf1 - pf0;
    int bgmode = dispcnt & 7;
    for (int p = 3; p >= 0; p--) {
        for (int bg = 3; bg >= 0; bg--) {
            if (!(dispcnt & (0x100 << bg)) || (r16(e, 8 + 2 * bg) & 3) != p ||
                !((pc_env->bgmask ? strtoul(pc_env->bgmask, 0, 16) : 15) >> bg & 1))
                continue;
            if (bg == 0 && e->is_a && (dispcnt & 8)) { /* 3D layer, at the render resolution */
                int sc = 1;
                const uint32_t *f = pc_gx_frame_hd(&sc);
                if (sc == N && pc_gx_width() == ow)
                    layer_merge(e, dst, f, np, 0);
                continue;
            }
            int kind = 0; /* 0 text, 1 affine, 2 extended */
            if (bg >= 2) {
                static const int table[7][2] = {{0, 0}, {0, 1}, {1, 1}, {0, 2}, {1, 2}, {2, 2}, {2, 2}};
                kind = table[bgmode][bg - 2];
            }
            if (N > 1 && kind == 0) {
                pc_upscale_set_capture(pc_capture());
                pc_upscale_open(pc_game_dir, N);
                layer_merge(e, dst, widen(upscaled_text(e, p * 5 + bg, N, bg, dispcnt), N, ow), np, bg);
                continue;
            }
            memset(layer_lo, 0, sizeof layer_lo);
            e->out = layer_lo;
            if (kind == 0)
                draw_text_bg(e, bg, dispcnt);
            else
                draw_affine_bg(e, bg, dispcnt, kind == 2);
            if (N > 1)
                layer_merge(e, dst, widen(upscaled(e, p * 5 + bg, N), N, ow), np, bg);
            else
                layer_merge(e, dst, widen(layer_lo, 1, ow), np, bg);
        }
        struct timespec ts0;
        clock_gettime(CLOCK_MONOTONIC, &ts0);
        if (dispcnt & 0x1000 && N > 1) {
            /* sprites: each plain object is enhanced on its own (so the result does not depend on where it is on the screen) and blitted at the
               output resolution; rotated / scaled objects are drawn at the DS resolution and enhanced as a layer */
            static uint32_t spr_semi[MAXW * H * MAXN * MAXN], spr_hi[MAXW * H * MAXN * MAXN], loc[64 * 64], layer_wide[MAXW * H],
                aff_hi[MAXW * H * MAXN * MAXN];
            static uint32_t bmp_lo[MAXW * H], bmp_hi[MAXW * H * MAXN * MAXN];
            int any_bmp =
                0; /* bitmap sprites (captured 3D pictures) are scaled plainly: they change every frame, so the block enhancer would never find them again */
            int wide = ow > W * N;
            text_prepass(e, dispcnt, N);
            int any_aff = 0, any_plain = 0, bx0 = 1 << 30, bx1 = 0, by0 = 1 << 30,
                by1 = 0; /* bounding box of the blitted sprites (spr_hi is kept zero elsewhere) */
            memset(layer_lo, 0, sizeof layer_lo);
            if (wide)
                memset(layer_wide, 0, (size_t)ow / N * H * 4);
            for (int i = 127; i >= 0; i--) {
                if (sprite_priority(e, i) != p)
                    continue;
                int info[5];
                draw_sprite_ex(e, i, dispcnt, 0, info);
                if (!info[2])
                    continue;
                if (((e->oam[i * 8 + 1] >> 2) & 3) == 3) {
                    if (!any_bmp)
                        memset(bmp_lo, 0, (size_t)(ow / N) * H * 4);
                    e->out = bmp_lo;
                    draw_sprite(e, i, dispcnt);
                    any_bmp = 1;
                    continue;
                }
                if (pc_env->trace_spr) {
                    static unsigned lastf, nfr;
                    static int nl;
                    if (pc_frame != lastf) {
                        lastf = pc_frame;
                        nl = 0;
                        if (pc_frame >= (unsigned)atoi(pc_env->trace_spr))
                            nfr++;
                    }
                    if (nl++ < 40 && nfr >= 1 && nfr <= 2 && pc_frame >= (unsigned)atoi(pc_env->trace_spr))
                        fprintf(stderr, "[spr] f%u eng %c #%d %dx%d at %d,%d affine %d prio %d mode %d text %d\n", pc_frame,
                                e->is_a ? 'A' : 'B', i, info[2], info[3], info[0], info[1], info[4], sprite_priority(e, i),
                                (e->oam[i * 8 + 1] >> 2) & 3, text_img[i] != 0);
                }
                if (info[4] || info[2] > 64 || info[3] > 64) {
                    e->out = wide ? layer_wide : layer_lo;
                    draw_sprite(e, i, dispcnt);
                    any_aff = 1;
                    continue;
                }
                int bw = info[2], bh = info[3], sx = info[0], sy = info[1];
                any_plain = 1;
                const uint32_t *himg = text_img[i];
                if (!himg) {
                    memset(loc, 0, (size_t)bw * bh * 4);
                    draw_sprite_ex(e, i, dispcnt, loc, info);
                    himg = sprite_hd(loc, bw, bh, N);
                }
                for (int py = 0; py < bh * N; py++) {
                    int Y = (((sy + py / N) & 255) * N) + py % N;
                    if (Y >= H * N)
                        continue;
                    for (int px = 0; px < bw * N; px++) {
                        int X = sx * N + px + xoff;
                        if (X < 0 || X >= ow)
                            continue;
                        uint32_t c = himg[py * bw * N + px], a = c >> 24;
                        if (!a)
                            continue;
                        if (X < bx0)
                            bx0 = X;
                        if (X >= bx1)
                            bx1 = X + 1;
                        if (Y < by0)
                            by0 = Y;
                        if (Y >= by1)
                            by1 = Y + 1;
                        uint32_t *d = &(spr_is_semi(e, i) ? spr_semi : spr_hi)[Y * ow + X];
                        if (a == 255 || !*d)
                            *d = c;
                        else {
                            uint32_t q = *d;
                            *d = 0xff000000u | ((((c >> 16) & 255) * a + ((q >> 16) & 255) * (255 - a)) / 255 << 16) |
                                 ((((c >> 8) & 255) * a + ((q >> 8) & 255) * (255 - a)) / 255 << 8) |
                                 (((c & 255) * a + (q & 255) * (255 - a)) / 255);
                        }
                    }
                }
            }
            if (any_bmp) {
                int ww = ow / N;
                memset(bmp_hi, 0, (size_t)np * 4);
                for (int y = 0; y < H; y++)
                    for (int x = 0; x < ww; x++) {
                        uint32_t c = bmp_lo[y * ww + x];
                        if (!c)
                            continue;
                        for (int dy = 0; dy < N; dy++)
                            for (int dx = 0; dx < N; dx++)
                                bmp_hi[(size_t)(y * N + dy) * ow + x * N + dx] = c;
                    }
                if (cap_ok[3] && cap_n[3] == N && ow == W * N && bank_sum(pc_vram_bank(3)) == cap_sum[3])
                    layer_merge(e, dst, cap_hi[3], np, 4); /* a captured picture shown by bitmap sprites: the render resolution copy */
                else
                    layer_merge(e, dst, bmp_hi, np, 4);
            }
            if (any_aff && wide) {
                int ww = ow / N;
                pc_upscale_rect(layer_wide, ww, ww, H, 0, 0, 1, aff_hi, ow, N);
                layer_merge(e, dst, aff_hi, np, 4);
            } else if (any_aff) {
                pc_upscale_rect(layer_lo, W, W, H, 0, 0, 1, aff_hi, W * N, N);
                layer_merge(e, dst, widen(aff_hi, N, ow), np, 4);
            }
            if (any_plain && bx1 > bx0) {
                semi_merge_rect(e, dst, spr_semi, ow, ow, 0, bx0, bx1, by0, by1, 4);
                layer_merge_rect(e, dst, spr_hi, ow, ow, 0, bx0, bx1, by0, by1, 4);
            } /* semi-transparent boxes first: the text sprites above them stay opaque */
            {
                struct timespec ts1;
                clock_gettime(CLOCK_MONOTONIC, &ts1);
                sprite_ms += (ts1.tv_sec - ts0.tv_sec) * 1000.0 + (ts1.tv_nsec - ts0.tv_nsec) / 1e6;
            }
        } else if (dispcnt & 0x1000) {
            static uint32_t layer_w1[MAXW * H], layer_w1s[MAXW * H];
            memset(layer_w1, 0, (size_t)ow * H * 4);
            memset(layer_w1s, 0, (size_t)ow * H * 4); /* (N = 1: ow is the width in DS pixels, the layer is as wide as the output) */
            for (int i = 127; i >= 0; i--)
                if (sprite_priority(e, i) == p) {
                    e->out = spr_is_semi(e, i) ? layer_w1s : layer_w1;
                    draw_sprite(e, i, dispcnt);
                }
            semi_merge_rect(e, dst, layer_w1s, ow, ow, 0, 0, ow, 0, H, 4);
            layer_merge(e, dst, layer_w1, np, 4);
        }
    }
    double pf2 = pf_now();
    pf_acc[1] += pf2 - pf1;
    if (ow > W * N) { /* holes left in the side areas (no 3D, no backdrop layer reaches them): continue the picture sideways */
        int xr = xoff + W * N;
        for (int y = 0; y < H * N; y++) {
            uint32_t *row = dst + (size_t)y * ow;
            uint8_t *id = top_id + (size_t)y * ow;
            for (int x = 0; x < xoff; x++)
                if (id[x] == 5)
                    row[x] = row[xoff];
            for (int x = xr; x < ow; x++)
                if (id[x] == 5)
                    row[x] = row[xr - 1];
        }
    }
    if (e->is_a)
        for (int y = 0; y < H; y++)
            for (int x = 0; x < ow / N && x < 342; x++) {
                int id = top_id[(size_t)(y * N + N / 2) * ow + x * N + N / 2];
                pc_ui_mask[y * 342 + x] = id != 5 && !(id == 0 && (dispcnt & 8));
            }
    double pf3 = pf_now();
    pf_acc[2] += pf3 - pf2;
    if (g_hud_only)
        return;
    apply_blend(e, dst, np);
    pf_acc[3] += pf_now() - pf3;
    uint32_t bright = r32(e, 0x6c);
    int factor = bright & 31;
    if (factor > 16)
        factor = 16;
    int bmode = (bright >> 14) & 3;
    if (factor && (bmode == 1 || bmode == 2)) {
        for (int i = 0; i < np; i++) {
            uint32_t c = dst[i], r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            if (bmode == 1) {
                r += (255 - r) * factor / 16;
                g += (255 - g) * factor / 16;
                b += (255 - b) * factor / 16;
            } else {
                r -= r * factor / 16;
                g -= g * factor / 16;
                b -= b * factor / 16;
            }
            dst[i] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
    }
}

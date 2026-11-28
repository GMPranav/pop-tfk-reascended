/* 2D remaster step: the full-screen bitmaps of the game (2d/bitmap, story pictures, logos, legal screens: ' PMB' header, one BIOS LZ10
   block holding 256x192 8-bit indices, then the path of the palette) and tile backgrounds (2d/playfield) are decoded exactly like
   the game does and fed through the 2D layer upscaler (upscale2d.c), whose block cache is then saved to <game>/data/hd2d/blocks_<N>x.hd.
   At run time the same blocks are found by their hash, so these screens appear enhanced with neural fidelity from the first frame. */
#include "remaster.h"
#include "pc_util.h"
#include "upscale2d.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* BIOS LZ10: type byte 0x10, 24-bit size, flag bytes (MSB first); a set flag = 2 byte (length-3, distance-1) token */
static int lz10(const uint8_t *d, size_t n, size_t off, uint8_t *out, size_t outn, size_t *end) {
    if (off + 4 > n || d[off] != 0x10 || (size_t)(d[off + 1] | (d[off + 2] << 8) | (d[off + 3] << 16)) != outn)
        return 0;
    size_t p = off + 4, o = 0;
    while (o < outn) {
        if (p >= n + 4)
            return 0;
        uint32_t fl = p < n ? d[p] : 0;
        p++;
        for (int i = 0; i < 8 && o < outn; i++) {
            if (fl & (0x80u >> i)) {
                if (p + 1 >= n + 4)
                    return 0;
                uint32_t b0 = p < n ? d[p] : 0,
                         b1 = p + 1 < n ? d[p + 1] : 0; /* some files lack the last byte of the stream: the game's reader sees zero */
                size_t len = (b0 >> 4) + 3, disp = (((size_t)b0 & 15) << 8 | b1) + 1;
                p += 2;
                if (disp > o)
                    return 0;
                for (size_t k = 0; k < len && o < outn; k++, o++)
                    out[o] = out[o - disp];
            } else {
                if (p >= n + 4)
                    return 0;
                out[o++] = p < n ? d[p] : 0;
                p++;
            }
        }
    }
    if (end)
        *end = p;
    return 1;
}

/* ---- tile backgrounds: VNFP playfield (map layers) + VNKT tilekit (8bpp tiles, palette) ---- */
enum { MG = 20, LW = 256 + 2 * MG };

/* draws the 32x32 map `map` (u16 entries, tile numbers start at base) into the wrapped, margin-padded picture big (LW x LW) like the 2D engine does */
static void draw_map(uint32_t *big, const uint16_t *map, const uint8_t *tiles, int ntiles, int base, const uint8_t *pal, uint32_t nc) {
    for (int y = -MG; y < 256 + MG; y++)
        for (int x = -MG; x < 256 + MG; x++) {
            int px = x & 255, py = y & 255;
            uint16_t ent = map[(py >> 3) * 32 + (px >> 3)];
            int tx = px & 7, ty = py & 7;
            if (ent & 0x400)
                tx = 7 - tx;
            if (ent & 0x800)
                ty = 7 - ty;
            int slot = ent & 0x3ff, t = slot >= 512 && slot < 960 ? slot - 512
                                        : slot >= 1 && slot < 512 ? slot + 447
                                                                  : -1; /* the game loads a kit into VRAM tile slots 512..959, then 1.. */
            (void)base;
            uint32_t c = 0;
            if (t >= 0 && t < ntiles) {
                uint8_t idx = tiles[t * 64 + ty * 8 + tx];
                if (idx)
                    c = idx < nc ? pc_rgb555((uint16_t)(pal[idx * 2] | (pal[idx * 2 + 1] << 8))) : pc_rgb555(0);
            }
            big[(y + MG) * LW + x + MG] = c;
        }
}

static int bake_playfield(const char *root, const char *path, int N, uint32_t *big, uint32_t *hi) {
    size_t dn;
    uint8_t *d = pc_slurp(path, &dn);
    int baked = 0;
    if (!d || dn < 40 || memcmp(d, "VNFP", 4)) {
        free(d);
        return 0;
    }
    uint32_t kl = pc_le32(d + 8);
    if (kl == 0 || kl > 200 || 12 + kl > dn) {
        free(d);
        return 0;
    }
    char kp[256], kf[900];
    memcpy(kp, d + 12, kl);
    kp[kl] = 0;
    snprintf(kf, sizeof kf, "%s/%s", root, kp);
    size_t kn;
    uint8_t *k = pc_slurp(kf, &kn);
    if (k && kn > 40 && !memcmp(k, "VNKT", 4)) {
        uint32_t ntiles = k[6] | (k[7] << 8), pl = pc_le32(k + 13);
        if (pl > 0 && pl < 200 && 17 + pl + 8 <= kn && ntiles > 0 && ntiles <= 1024) {
            char pp[256], pf[900];
            memcpy(pp, k + 17, pl);
            pp[pl] = 0;
            snprintf(pf, sizeof pf, "%s/%s", root, pp);
            size_t pn;
            uint8_t *pal = pc_slurp(pf, &pn);
            uint8_t *tiles = (uint8_t *)malloc((size_t)ntiles * 64);
            size_t lzo = 17 + pl + 4, end = 0;
            if (pal && pn > 8 && !memcmp(pal, "TTLP", 4) && tiles && lz10(k, kn, lzo, tiles, (size_t)ntiles * 64, &end)) {
                uint32_t nc = pc_le32(pal + 4) / 2;
                if (nc > (pn - 8) / 2)
                    nc = (uint32_t)((pn - 8) / 2);
                for (size_t i = 12 + kl; i + 8 < dn; i++) { /* map layers: LZ10 blocks of 32x32 u16 entries */
                    uint16_t map[1024];
                    if (d[i] == 0x10 && d[i + 1] == 0 && d[i + 2] == 8 && d[i + 3] == 0 && lz10(d, dn, i, (uint8_t *)map, 2048, 0)) {
                        int lo = 0x7fffffff, nz = 0;
                        for (int e = 0; e < 1024; e++) {
                            int t = map[e] & 0x3ff;
                            if (t) {
                                nz++;
                                if (t < lo)
                                    lo = t;
                            }
                        }
                        if (nz) {
                            draw_map(big, map, tiles, (int)ntiles, lo, pal + 8,
                                     nc); /* the kit is loaded so that its first used tile is the lowest entry */
                            pc_upscale_rect(big + MG * LW + MG, LW, 256, 256, 0, 0, 2, hi, 256 * N, N);
                            baked++;
                        }
                    }
                }
            }
            free(tiles);
            free(pal);
        }
    }
    free(k);
    free(d);
    return baked;
}

typedef struct {
    char **p;
    int n, cap;
} FileList;
static void add_file(FileList *l, const char *s) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->p = (char **)realloc(l->p, (size_t)l->cap * sizeof(char *));
    }
    l->p[l->n++] = strdup(s);
}
static void walk_apl(const char *dir, FileList *l) {
    char pat[900];
    snprintf(pat, sizeof pat, "%s/*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, ".."))
            continue;
        char sub[900];
        snprintf(sub, sizeof sub, "%s/%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            walk_apl(sub, l);
        } else {
            const char *dot = strrchr(fd.cFileName, '.');
            if (dot && !strcmp(dot, ".apl"))
                add_file(l, sub);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

int pc_remaster_2d(const char *game_dir, int N, void (*progress)(int done, int total), char *err, size_t errsz) {
    if (N < 2 || N > 4)
        return 0;                           /* nothing to enhance at the native resolution */
    if (pc_upscale_prepared(game_dir, N)) { /* done before, or a neural pack covers it */
        if (progress)
            progress(100, 100);
        return 0;
    }
    char root[600], pat[700];
    snprintf(root, sizeof root, "%s/data/files", game_dir);
    snprintf(pat, sizeof pat, "%s/2d/bitmap/*", root);
    char names[128][64];
    int nn = 0;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        PC_FAIL("no bitmaps under %s", pat);
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && nn < 128 && strlen(fd.cFileName) < 64)
            strcpy(names[nn++], fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    /* Collect all playfield backgrounds (levels, menus, map) */
    char pf_dir[700];
    snprintf(pf_dir, sizeof pf_dir, "%s/2d/playfield", root);
    FileList pfl = {0};
    walk_apl(pf_dir, &pfl);

    int total_tasks = nn + pfl.n;
    int done_tasks = 0;

    pc_upscale_open(game_dir, N);
    pc_upscale_clear(); /* clear old algorithmic cache so all blocks are neural-enhanced */

    uint32_t *lo = (uint32_t *)malloc(256 * 192 * 4), *hi = (uint32_t *)malloc((size_t)256 * N * 192 * N * 4);
    uint8_t *idx = (uint8_t *)malloc(256 * 192);

    /* 1. Full-screen bitmaps (story cutscenes, legal, logos) */
    for (int i = 0; i < nn; i++) {
        char path[800];
        snprintf(path, sizeof path, "%s/2d/bitmap/%s", root, names[i]);
        size_t dn, end = 0;
        uint8_t *d = pc_slurp(path, &dn);
        if (d && dn > 16 && !memcmp(d, " PMB", 4) && lz10(d, dn, 8, idx, 256 * 192, &end) && end + 4 <= dn) {
            uint32_t pl = pc_le32(d + end);
            if (pl > 0 && pl < 200 && end + 4 + pl <= dn) {
                char pp[256], pf[900];
                memcpy(pp, d + end + 4, pl);
                pp[pl] = 0;
                snprintf(pf, sizeof pf, "%s/%s", root, pp);
                size_t pn;
                uint8_t *p = pc_slurp(pf, &pn);
                if (p && pn > 8 && !memcmp(p, "TTLP", 4)) {
                    uint32_t nc = pc_le32(p + 4) / 2;
                    if (nc > (pn - 8) / 2)
                        nc = (uint32_t)((pn - 8) / 2);
                    for (int k = 0; k < 256 * 192; k++)
                        lo[k] = !idx[k]       ? 0
                                : idx[k] < nc ? pc_rgb555((uint16_t)(p[8 + idx[k] * 2] | (p[9 + idx[k] * 2] << 8)))
                                              : pc_rgb555(0);
                    pc_upscale_layer(lo, hi, N);
                }
                free(p);
            }
        }
        free(d);
        done_tasks++;
        if (progress)
            progress(done_tasks, total_tasks);
    }
    free(lo);
    free(hi);
    free(idx);

    /* 2. Playfield backgrounds (all level dunes/ruins, map, menus) */
    if (pfl.n > 0) {
        uint32_t *big = (uint32_t *)malloc((size_t)LW * LW * 4), *hi2 = (uint32_t *)malloc((size_t)256 * N * 256 * N * 4);
        for (int i = 0; i < pfl.n; i++) {
            bake_playfield(root, pfl.p[i], N, big, hi2);
            free(pfl.p[i]);
            done_tasks++;
            if (progress)
                progress(done_tasks, total_tasks);
        }
        free(big);
        free(hi2);
    }
    free(pfl.p);

    pc_upscale_save();
    return 0;
}

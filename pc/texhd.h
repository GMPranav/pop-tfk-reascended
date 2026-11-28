/* HD texture lookup / sampling (texhd.c) */
#ifndef PC_TEXHD_H
#define PC_TEXHD_H
#include <stdint.h>
typedef struct {
    int w, h, S, nlev, alpha, lw[8], lh[8];
    uint8_t *lv[8];
    uint32_t crc;
} HdTex;                                 /* native size, scale, mip levels (RGBA8, straight) */
int pc_texhd_init(const char *game_dir); /* 1 when data/textures_hd/tex.hd was loaded */
/* opaque: the game uses the texture with colour 0 opaque (palette formats without the transparency bit): only entries without alpha match */
const HdTex *pc_texhd_find(uint32_t crc, int fmt, int w, int h, const uint8_t *pal, int pal_avail, int opaque);
/* wf: bit0 repeat S, bit1 repeat T, bit2 mirror S, bit3 mirror T */
void pc_texhd_sample(const HdTex *t, float u, float v, float lod, int wf, float *out);
#endif

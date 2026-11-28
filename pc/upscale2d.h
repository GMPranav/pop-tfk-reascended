/* 2D layer upscaler (upscale2d.c) */
#ifndef PC_UPSCALE2D_H
#define PC_UPSCALE2D_H
#include <stdint.h>
void pc_upscale_layer(const uint32_t *lo, uint32_t *hi, int N); /* 256x192 layer (alpha 0 = transparent) -> (256N)x(192N) */
void pc_upscale_rect(const uint32_t *src, int stride, int sw, int sh, int gx, int gy, int edge, uint32_t *dst, int dstride, int N);
void pc_upscale_set_capture(int on);               /* before pc_upscale_open: record the blocks the neural pack lacks */
void pc_upscale_open(const char *game_dir, int N); /* load data/hd2d/blocks_<N>x.hd (once) */
void pc_upscale_save(void);                        /* write the cache back if it grew */
void pc_upscale_clear(void);
extern unsigned pc_upscale_hits, pc_upscale_misses;
/* 1 when <game_dir>/data/hd2d already holds prepared blocks for this scale (the baked file or the neural pack) */
int pc_upscale_prepared(const char *game_dir, int N);
#endif

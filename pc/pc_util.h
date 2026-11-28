/* Small helpers shared by the game and the launcher (no dependency on the rest of the port). */
#ifndef PC_UTIL_H
#define PC_UTIL_H
#include <stddef.h>
#include <stdint.h>

/* The whole of a file in a malloc'd buffer (at least one byte long), its length in *size (may be null); 0 if it cannot be read. */
uint8_t *pc_slurp(const char *path, size_t *size);

/* A binary PPM picture of w x h pixels 0x??RRGGBB, rows from the top. 1 when written. */
int pc_write_ppm(const char *path, const uint32_t *pixels, int w, int h);

/* the zeroth order modified Bessel function (Kaiser windows of the resamplers) */
double pc_bessel_i0(double x);

/* little endian fields of the game's files */
static inline uint32_t pc_le16(const uint8_t *p) {
    return p[0] | (p[1] << 8);
}
static inline uint32_t pc_le32(const uint8_t *p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void pc_wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* a DS 15 bit colour as opaque 0xAARRGGBB */
static inline uint32_t pc_rgb555(uint16_t c) {
    uint32_t r = (c & 31) << 3, g = ((c >> 5) & 31) << 3, b = ((c >> 10) & 31) << 3;
    return 0xff000000u | ((r | (r >> 5)) << 16) | ((g | (g >> 5)) << 8) | (b | (b >> 5));
}

/* index i of a row of n texels: wrapped around when the texture repeats, else clamped to the edge */
static inline int pc_wrapi(int i, int n, int periodic) {
    if (periodic) {
        if (!(n & (n - 1)))
            return i & (n - 1);
        i %= n;
        return i < 0 ? i + n : i;
    }
    return i < 0 ? 0 : i >= n ? n - 1 : i;
}

/* in an extraction step with `char *err, size_t errsz` parameters: say why and return 1 (needs <stdio.h>) */
#define PC_FAIL(...)                                                                                                                       \
    do {                                                                                                                                   \
        if (err)                                                                                                                           \
            snprintf(err, errsz, __VA_ARGS__);                                                                                             \
        return 1;                                                                                                                          \
    } while (0)

#endif

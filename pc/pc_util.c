/* Small helpers shared by the game and the launcher: see pc_util.h. */
#include "pc_util.h"
#include <stdio.h>
#include <stdlib.h>

uint8_t *pc_slurp(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = n >= 0 ? (uint8_t *)malloc(n ? (size_t)n : 1) : 0;
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(b);
        return 0;
    }
    fclose(f);
    if (size)
        *size = (size_t)n;
    return b;
}

int pc_write_ppm(const char *path, const uint32_t *pixels, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        uint8_t px[3] = {(uint8_t)(pixels[i] >> 16), (uint8_t)(pixels[i] >> 8), (uint8_t)pixels[i]};
        fwrite(px, 1, 3, f);
    }
    return fclose(f) == 0;
}

double pc_bessel_i0(double x) {
    double s = 1, t = 1;
    for (int k = 1; k < 40; k++) {
        t *= (x / (2 * k)) * (x / (2 * k));
        s += t;
    }
    return s;
}

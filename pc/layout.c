/* Layout of the DS screens on the 16:9 canvas for every scene class (see pc_layout.h). All rectangles are in canvas units (1280x720). */
#include "pc_layout.h"
#include <string.h>

#include "pc.h"
#include <stdlib.h>

int pc_canvas_w = 1280, pc_canvas_h = 720;

int pc_screen_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        mode = pc_env->screenmode ? atoi(pc_env->screenmode) : pc_cfg_int("ScreenMode", 1);
        if (mode < 0 || mode > 2)
            mode = 1;
        if (mode == 2 && !pc_env->wide_experimental)
            mode = 1;
    } /* 16:9 is parked (docs/WIDESCREEN.md): only with PC_WIDE_EXPERIMENTAL=1 */
    return mode;
}

void pc_layout_init(void) {
    int m = pc_screen_mode();
    if (m == 2) {
        pc_canvas_w = 1280;
        pc_canvas_h = 720;
    } else if (m == 1) {
        pc_canvas_w = 1024;
        pc_canvas_h = 768;
    } else {
        pc_canvas_w = 256;
        pc_canvas_h = 384;
    }
}

static void fit(int sw, int sh, int *dx, int *dy, int *dw, int *dh) { /* sw x sh scaled into the canvas, aspect kept, centred */
    int w = PC_LOGICAL_W, h = (int)((long long)PC_LOGICAL_W * sh / sw);
    if (h > PC_LOGICAL_H) {
        h = PC_LOGICAL_H;
        w = (int)((long long)PC_LOGICAL_H * sw / sh);
    }
    *dw = w;
    *dh = h;
    *dx = (PC_LOGICAL_W - w) / 2;
    *dy = (PC_LOGICAL_H - h) / 2;
}

int pc_layout_blits(const PcFrameInfo *fi, PcBlit out[2]) {
    int n = 0, dx, dy, dw, dh;
    switch (fi->mode) {
        case PC_LAYOUT_TOP:
            fit(256, 192, &dx, &dy, &dw, &dh);
            out[n++] = (PcBlit){0, 0, 0, fi->up_w, fi->h, dx, dy, dw, dh};
            break;
        case PC_LAYOUT_BOTTOM:
            fit(256, 192, &dx, &dy, &dw, &dh);
            out[n++] = (PcBlit){1, 0, 0, fi->lo_w, fi->h, dx, dy, dw, dh};
            break;
        case PC_LAYOUT_WIDE: { /* the wide screen fills the canvas (16:9 up to rounding) */
            int w = fi->wide_upper ? fi->up_w : fi->lo_w;
            fit(w, fi->h, &dx, &dy, &dw, &dh);
            out[n++] = (PcBlit){fi->wide_upper ? 0 : 1, 0, 0, w, fi->h, dx, dy, dw, dh};
            break;
        }
        default: /* both screens stacked, centred (pillarboxed) */
            fit(256, 384, &dx, &dy, &dw, &dh);
            out[n++] = (PcBlit){0, 0, 0, fi->up_w, fi->h, dx, dy, dw, dh / 2};
            out[n++] = (PcBlit){1, 0, 0, fi->lo_w, fi->h, dx, dy + dh / 2, dw, dh / 2};
            break;
    }
    return n;
}

int pc_layout_touch(const PcFrameInfo *fi, int lx, int ly, int *tx, int *ty) {
    PcBlit b[2];
    int n = pc_layout_blits(fi, b), i, want = fi->mode == PC_LAYOUT_WIDE && fi->wide_upper ? 0 : 1;
    if (fi->mode == PC_LAYOUT_TOP)
        return 0; /* the stylus belongs to the bottom screen */
    for (i = 0; i < n; i++)
        if (b[i].src == want)
            break;
    if (i == n)
        return 0;
    if (lx < b[i].dx || ly < b[i].dy || lx >= b[i].dx + b[i].dw || ly >= b[i].dy + b[i].dh)
        return 0;
    int bx = (lx - b[i].dx) * b[i].sw / b[i].dw, by = (ly - b[i].dy) * b[i].sh / b[i].dh; /* buffer pixels */
    int x = bx / fi->scale, y = by / fi->scale;
    if (fi->mode == PC_LAYOUT_WIDE) {
        int ww = b[i].sw / fi->scale;
        if (x >= 0 && x < ww && y >= 0 && y < 192 && pc_ui_mask[y * 342 + x])
            x -= (ww - 256) / 2; /* 2D elements (HUD, buttons) live in the 4:3 area in the middle of the wide picture */
        else
            x = 128 +
                (x - ww / 2) * 9 /
                    10; /* the 3D scene: the game's picks scale the offset from the centre by about 0.9 (measured on the map nodes), beyond 255 on the far side areas */
    }
    *tx = fi->mode == PC_LAYOUT_WIDE ? x : x < 0 ? 0 : x > 255 ? 255 : x;
    *ty = y < 0 ? 0 : y > 191 ? 191 : y;
    return 1;
}

void pc_layout_compose(const PcFrameInfo *fi, const uint32_t *upper, const uint32_t *lower, uint32_t *dst, int dw, int dh) {
    PcBlit b[2];
    int n = pc_layout_blits(fi, b);
    for (int i = 0; i < dw * dh; i++)
        dst[i] = 0xff000000u;
    for (int k = 0; k < n; k++) {
        const uint32_t *src = b[k].src ? lower : upper;
        int x0 = b[k].dx * dw / PC_LOGICAL_W, x1 = (b[k].dx + b[k].dw) * dw / PC_LOGICAL_W, y0 = b[k].dy * dh / PC_LOGICAL_H,
            y1 = (b[k].dy + b[k].dh) * dh / PC_LOGICAL_H;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                int sx = (x - x0) * b[k].sw / (x1 - x0), sy = (y - y0) * b[k].sh / (y1 - y0);
                dst[y * dw + x] = src[sy * b[k].sw + sx];
            }
    }
}

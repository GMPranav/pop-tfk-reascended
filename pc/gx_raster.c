/* The software rasterizer (used when the GPU renderer is off or unavailable): one band of rows per thread. */
#include "gx_internal.h"

/* ---- rasterizer ---- */
uint32_t g_dcnt, g_atref, g_toon[32]; /* registers read once per frame (the bands are rasterized in parallel) */
static void put_pixel(int x, int y, float z, uint32_t attrw, float r, float g, float b, float a, float depth_equal_eps) {
    (void)depth_equal_eps;
    int i = y * RW + x;
    int ia = (int)(a + 0.5f);
    if (ia <= 0)
        return;
    if (attrw & 0x4000) {
        if (fabsf(z - depth_buf[i]) > 0.002f)
            return;
    } else if (z >= depth_buf[i])
        return;
    uint32_t dcnt = g_dcnt;
    if ((dcnt & 4) && ia < (int)g_atref)
        return;
    uint32_t old = frame_buf[i], olda = old >> 24, R, G, B, A = ia * 255 / 31;
    if (hd_color) {
        r = r < 0 ? 0 : r > 31 ? 31 : r;
        g = g < 0 ? 0 : g > 31 ? 31 : g;
        b = b < 0 ? 0 : b > 31 ? 31 : b;
        R = (uint32_t)(r * (255.0f / 31) + 0.5f);
        G = (uint32_t)(g * (255.0f / 31) + 0.5f);
        B = (uint32_t)(b * (255.0f / 31) + 0.5f);
    } else {
        int ir = (int)(r + 0.5f), ig = (int)(g + 0.5f), ib = (int)(b + 0.5f);
        if (ir > 31)
            ir = 31;
        if (ig > 31)
            ig = 31;
        if (ib > 31)
            ib = 31;
        R = ir * 255 / 31;
        G = ig * 255 / 31;
        B = ib * 255 / 31;
    }
    if (ia < 31 && (dcnt & 8) && olda) {
        R = (R * ia + ((old >> 16) & 255) * (31 - ia)) / 31;
        G = (G * ia + ((old >> 8) & 255) * (31 - ia)) / 31;
        B = (B * ia + (old & 255) * (31 - ia)) / 31;
        if (A < olda)
            A = olda;
    }
    frame_buf[i] = (A << 24) | (R << 16) | (G << 8) | B;
    if (ia == 31 || (attrw & 0x800))
        depth_buf[i] = z;
}

static inline float fastlog2(float x) {
    union {
        float f;
        uint32_t i;
    } u = {x};
    return (float)u.i * 1.1920928955078125e-7f - 126.94269504f;
}
static void draw_tri(const Poly *p, int i0, int i1, int i2, int ylo, int yhi) {
    float k = (float)rs;
    float x0 = p->x[i0] * k, y0 = p->y[i0] * k, x1 = p->x[i1] * k, y1 = p->y[i1] * k, x2 = p->x[i2] * k, y2 = p->y[i2] * k;
    float den = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (fabsf(den) < 1e-9f)
        return;
    int minx = (int)floorf(fminf(x0, fminf(x1, x2))), maxx = (int)ceilf(fmaxf(x0, fmaxf(x1, x2)));
    int miny = (int)floorf(fminf(y0, fminf(y1, y2))), maxy = (int)ceilf(fmaxf(y0, fmaxf(y1, y2)));
    if (minx < 0)
        minx = 0;
    if (miny < 0)
        miny = 0;
    if (maxx > RW - 1)
        maxx = RW - 1;
    if (maxy > RH - 1)
        maxy = RH - 1;
    uint32_t dcnt = g_dcnt;
    if (miny < ylo)
        miny = ylo;
    if (maxy > yhi - 1)
        maxy = yhi - 1;
    if (miny > maxy)
        return;
    int textured = (dcnt & 1) && ((p->tex >> 26) & 7);
    int pmode = (p->attr >> 4) & 3, palpha = (p->attr >> 16) & 31;
    float inv = 1 / den, aw = (float)palpha;
    float dl1x = (y2 - y0) * inv, dl1y = -(x2 - x0) * inv, dl2x = -(y1 - y0) * inv, dl2y = (x1 - x0) * inv;
    float dl0x = -(dl1x + dl2x), dl0y = -(dl1y + dl2y);
    float dqx = dl0x * p->iw[i0] + dl1x * p->iw[i1] + dl2x * p->iw[i2], dqy = dl0y * p->iw[i0] + dl1y * p->iw[i1] + dl2y * p->iw[i2];
    float nsx = dl0x * p->iw[i0] * p->s[i0] + dl1x * p->iw[i1] * p->s[i1] + dl2x * p->iw[i2] * p->s[i2],
          nsy = dl0y * p->iw[i0] * p->s[i0] + dl1y * p->iw[i1] * p->s[i1] + dl2y * p->iw[i2] * p->s[i2];
    float ntx = dl0x * p->iw[i0] * p->t[i0] + dl1x * p->iw[i1] * p->t[i1] + dl2x * p->iw[i2] * p->t[i2],
          nty = dl0y * p->iw[i0] * p->t[i0] + dl1y * p->iw[i1] * p->t[i1] + dl2y * p->iw[i2] * p->t[i2];
    for (int y = miny; y <= maxy; y++)
        for (int x = minx; x <= maxx; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float l1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) * inv;
            float l2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) * inv;
            float l0 = 1 - l1 - l2;
            if (l0 < -1e-5f || l1 < -1e-5f || l2 < -1e-5f)
                continue;
            float z = l0 * p->z[i0] + l1 * p->z[i1] + l2 * p->z[i2];
            if (z < -1 || z > 1)
                continue;
            if (!(p->attr & 0x4000) && z >= depth_buf[y * RW + x])
                continue;
            float q0 = l0 * p->iw[i0], q1 = l1 * p->iw[i1], q2 = l2 * p->iw[i2], qs = q0 + q1 + q2;
            if (qs <= 0)
                continue;
            float qs0 = qs;
            q0 /= qs;
            q1 /= qs;
            q2 /= qs;
            float r = q0 * p->r[i0] + q1 * p->r[i1] + q2 * p->r[i2], g = q0 * p->g[i0] + q1 * p->g[i1] + q2 * p->g[i2],
                  b = q0 * p->b[i0] + q1 * p->b[i1] + q2 * p->b[i2];
            float a = aw;
            if (pmode == 2) {                      /* toon / highlight: shade table indexed by the vertex red */
                uint32_t tc = g_toon[(int)r & 31]; /* 32 halfword entries */
                if (!(dcnt & 2)) {
                    r = (float)(tc & 31);
                    g = (float)((tc >> 5) & 31);
                    b = (float)((tc >> 10) & 31);
                }
            }
            if (textured) {
                float s = q0 * p->s[i0] + q1 * p->s[i1] + q2 * p->s[i2], t = q0 * p->t[i0] + q1 * p->t[i1] + q2 * p->t[i2];
                float tr, tg, tb, ta;
                if (p->hd) { /* HD texture: level chosen from the screen-space derivatives of (s, t) */
                    float iq = 1.0f / qs0;
                    float dsx = (nsx - s * dqx) * iq, dtx = (ntx - t * dqx) * iq, dsy = (nsy - s * dqy) * iq, dty = (nty - t * dqy) * iq;
                    float g2 = fmaxf(dsx * dsx + dtx * dtx, dsy * dsy + dty * dty);
                    float lod = g2 > 0 ? 0.5f * fastlog2(g2 * (1.0f / 256) * (float)p->hd->S * (float)p->hd->S) : 0;
                    float o[4];
                    pc_texhd_sample(p->hd, s * (1.0f / 16), t * (1.0f / 16), lod, (p->tex >> 16) & 15, o);
                    tr = o[0] * (31.0f / 255);
                    tg = o[1] * (31.0f / 255);
                    tb = o[2] * (31.0f / 255);
                    ta = o[3] * 31.0f;
                } else {
                    uint32_t tx = texel(p->tex, p->pltt, (int)floorf(s / 16.0f), (int)floorf(t / 16.0f));
                    tr = (float)(tx & 31);
                    tg = (float)((tx >> 5) & 31);
                    tb = (float)((tx >> 10) & 31);
                    ta = (float)((tx >> 16) & 31);
                }
                if (pmode == 1) {
                    r = (tr * ta + r * (31 - ta)) / 31;
                    g = (tg * ta + g * (31 - ta)) / 31;
                    b = (tb * ta + b * (31 - ta)) / 31;
                } else {
                    r = tr * (r + 1) / 32;
                    g = tg * (g + 1) / 32;
                    b = tb * (b + 1) / 32;
                    a = ta * aw / 31;
                }
                if (pmode == 2 && (dcnt & 2)) {}
            }
            put_pixel(x, y, z, p->attr, r, g, b, a, 0);
        }
}

/* one band = rows [y0, y1) of the 256x192 screen (= rows y0*rs .. y1*rs of the render target): clear, rasterize every polygon, box-filter to 256x192 */
typedef struct {
    int y0, y1;
    uint32_t col;
    float cz;
} Band;
static void render_band(const Band *bd) {
    int ylo = bd->y0 * rs, yhi = bd->y1 * rs;
    for (int i = ylo * RW; i < yhi * RW; i++) {
        frame_buf[i] = bd->col;
        depth_buf[i] = bd->cz;
    }
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < npolys; k++) {
            const Poly *p = &polys[k];
            int pa = (p->attr >> 16) & 31;
            {
                static int only = -1;
                if (only < 0)
                    only = pc_env->onlytg ? atoi(pc_env->onlytg) : 0;
                if (only && ((p->tex >> 30) & 3) != (uint32_t)(only - 1))
                    continue;
            } /* PC_ONLYTG=n+1: draw only polygons with texgen mode n (debug) */
            {
                static long only_tex = -2;
                if (only_tex == -2)
                    only_tex = pc_env->onlytex ? (long)strtoul(pc_env->onlytex, 0, 16) : -1;
                if (only_tex != -1 && p->tex != (uint32_t)only_tex)
                    continue;
            } /* PC_ONLYTEX=hex: only polygons with this TEXIMAGE_PARAM (debug) */
            {
                static float ymax = -1;
                if (ymax < 0)
                    ymax = pc_env->onlyy ? (float)atof(pc_env->onlyy) : 0;
                if (ymax > 0) {
                    float ys = 0;
                    for (int i = 0; i < p->n; i++)
                        ys += p->y[i];
                    if (ys / p->n >= ymax)
                        continue;
                }
            } /* PC_ONLYY=n: only polygons whose mean y is above n (debug) */
            if (pa == 0 || (pa < 31) != pass || ((p->attr >> 4) & 3) == 3)
                continue; /* wireframe and shadow polygons: not implemented */
            int fmt = (p->tex >> 26) & 7;
            if (fmt == 7) {
                uint32_t base = (p->tex & 0xffff) * 8;
                int tw = 8 << ((p->tex >> 20) & 7), th = 8 << ((p->tex >> 23) & 7);
                int any_opaque = 0;
                for (int i = 0; i < tw * th; i++) {
                    if (tex16(base + i * 2) & 0x8000) {
                        any_opaque = 1;
                        break;
                    }
                }
                if (!any_opaque)
                    continue;
            }
            for (int v = 1; v + 1 < p->n; v++)
                draw_tri(p, 0, v, v + 1, ylo, yhi);
        }
    memcpy(front_buf + (size_t)ylo * RW, frame_buf + (size_t)ylo * RW, (size_t)(yhi - ylo) * RW * 4);
    if (fw == W * rs)
        for (int y = bd->y0; y < bd->y1; y++)
            for (int x = 0; x < W; x++) { /* 256x192 version for the 2D compositor: box average */
                uint32_t a = 0, r = 0, g = 0, b = 0;
                for (int dy = 0; dy < rs; dy++)
                    for (int dx = 0; dx < rs; dx++) {
                        uint32_t c = frame_buf[(y * rs + dy) * RW + x * rs + dx], ca = c >> 24;
                        a += ca;
                        r += ((c >> 16) & 255) * ca;
                        g += ((c >> 8) & 255) * ca;
                        b += (c & 255) * ca;
                    }
                uint32_t n = (uint32_t)(rs * rs);
                if (a) {
                    r /= a;
                    g /= a;
                    b /= a;
                }
                low_buf[y * W + x] = ((a / n) << 24) | (r << 16) | (g << 8) | b;
            }
}
static void *band_thread(void *arg) {
    render_band((const Band *)arg);
    return 0;
}

void render_bands(uint32_t col, float cz) {
    static int nthreads = -1;
    if (nthreads < 0) {
        nthreads = pc_cfg_int("RenderThreads", 0);
        if (nthreads <= 0)
            nthreads = getenv("NUMBER_OF_PROCESSORS") ? atoi(getenv("NUMBER_OF_PROCESSORS")) / 2 : 2;
        if (nthreads < 1)
            nthreads = 1;
        if (nthreads > 8)
            nthreads = 8;
    }
    int nt = rs == 1 && nthreads > 2 ? 2 : nthreads;
    Band bd[8];
    pthread_t th[8];
    for (int i = 0; i < nt; i++) {
        bd[i].y0 = H * i / nt;
        bd[i].y1 = H * (i + 1) / nt;
        bd[i].col = col;
        bd[i].cz = cz;
    }
    for (int i = 1; i < nt; i++)
        pthread_create(&th[i], 0, band_thread, &bd[i]);
    render_band(&bd[0]);
    for (int i = 1; i < nt; i++)
        pthread_join(th[i], 0);
}

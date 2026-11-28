/* Procedural effects of the GPU renderer: see gx_fx.h. */
#include "gx_fx.h"

static void
pq_plane(const double *m, double r0, double r1, double r2,
         float *o) { /* least squares plane v = o0 + o1 x + o2 y through the polygon corners (depth and 1/w are linear on the screen) */
    double A[3][3] = {{m[0], m[1], m[2]}, {m[1], m[3], m[4]}, {m[2], m[4], m[5]}}, r[3] = {r0, r1, r2};
    double d = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) +
               A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
    if (fabs(d) < 1e-6 * (m[0] * m[0] * m[0] + 1)) {
        o[0] = (float)(r0 / m[0]);
        o[1] = o[2] = 0;
        return;
    }
    for (int k = 0; k < 3; k++) {
        double B[3][3];
        memcpy(B, A, sizeof B);
        for (int a = 0; a < 3; a++)
            B[a][k] = r[a];
        o[k] = (float)((B[0][0] * (B[1][1] * B[2][2] - B[1][2] * B[2][1]) - B[0][1] * (B[1][0] * B[2][2] - B[1][2] * B[2][0]) +
                        B[0][2] * (B[1][0] * B[2][1] - B[1][1] * B[2][0])) /
                       d);
    }
}
static void pq_add(GlrVtx *vb, int *nv, GlrBatch *bb, int *nb, float cx, float cy, float hx, float hy, const float *zp, const float *ip,
                   float bias, float pxw, float hh, float r, float g, float b, int tex, int tw, int th, float pal) {
    static const float
        qx[6] = {-1, 1, 1, -1, 1, -1},
        qy[6] = {-1, -1, 1,
                 -1, 1,  1}; /* an additive, depth tested textured rectangle (screen space), in the plane of the polygons it replaces */
    if (pal <= 0.05f)
        return;
    GlrBatch *gb = &bb[(*nb)++];
    memset(gb, 0, sizeof *gb);
    gb->first = *nv;
    gb->count = 6;
    gb->tex = tex;
    gb->tw = tw;
    gb->th = th;
    gb->pmode = 0;
    gb->pass = 1;
    gb->palpha = fminf(31.0f, pal);
    gb->depth_write = 0;
    gb->wf = 0;
    gb->pid = -3;
    for (int j = 0; j < 6; j++) {
        GlrVtx *o = &vb[(*nv)++];
        float sx = cx + qx[j] * hx, sy = cy + qy[j] * hy, w = 1.0f / fmaxf(ip[0] + ip[1] * cx + ip[2] * cy, 1e-4f),
              z = fminf(fmaxf(zp[0] + zp[1] * sx + zp[2] * sy, zp[3] - 0.004f), zp[4] + 0.004f) + bias;
        o->x = (sx * 2.0f / pxw - 1.0f) * w;
        o->y = (sy * 2.0f / hh - 1.0f) * w;
        o->z = z * w;
        o->w = w;
        o->r = r;
        o->g = g;
        o->b = b;
        o->s = (qx[j] > 0 ? tw : 0) * 16.0f;
        o->t = (qy[j] > 0 ? th : 0) * 16.0f;
        o->nx = o->ny = 0;
        o->nz = 1;
        o->vx = o->vy = o->vz = 0;
    }
}
static float pq_smooth(float a, float b, float x) {
    float t = fminf(1.0f, fmaxf(0.0f, (x - a) / (b - a)));
    return t * t * (3 - 2 * t);
}

void fx_begin(GxFx *fx) {
    memset(fx, 0, sizeof *fx);
    fx->las.z = -2; /* the boss arena's laser (textured quads of one texture, whatever the palette) is replaced by a clean beam. The same
                       texture also makes the sparkles around the crystals, so only a long thin white core counts as a beam */
    if (pc_gx_narrow)
        for (int k = 0; k < npolys && fx->nspk < 32; k++) {
            const Poly *p = &polys[k];
            if (((p->tex >> 26) & 7) != 1 || p->tex != 0x45231bda || ((p->attr >> 4) & 3) == 3)
                continue;
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
            for (int i = 0; i < p->n; i++) {
                if (p->x[i] < x0)
                    x0 = p->x[i];
                if (p->x[i] > x1)
                    x1 = p->x[i];
                if (p->y[i] < y0)
                    y0 = p->y[i];
                if (p->y[i] > y1)
                    y1 = p->y[i];
            }
            if (fmaxf(x1 - x0, y1 - y0) <= 50) {
                fx->spk[fx->nspk][0] = 0.5f * (x0 + x1);
                fx->spk[fx->nspk][1] = 0.5f * (y0 + y1);
                fx->nspk++;
            }
        }
    if (pc_gx_narrow && !pc_env->nolaser) {
        for (int pass2 = 0; pass2 < 2 && !fx->laser_on;
             pass2++) { /* pass 0: the white core quads only (the straightest line), pass 1: all quads of the texture */
            memset(&fx->las, 0, sizeof fx->las);
            fx->las.z = -2;
            for (int k = 0; k < npolys; k++) {
                const Poly *p = &polys[k];
                if (((p->tex >> 26) & 7) != 1 || p->tex != 0x45231bda || ((p->attr >> 4) & 3) == 3)
                    continue;
                float cr_ = 0, cg_ = 0, cb_ = 0, x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
                for (int i = 0; i < p->n; i++) {
                    cr_ += p->r[i];
                    cg_ += p->g[i];
                    cb_ += p->b[i];
                    if (p->x[i] < x0)
                        x0 = p->x[i];
                    if (p->x[i] > x1)
                        x1 = p->x[i];
                    if (p->y[i] < y0)
                        y0 = p->y[i];
                    if (p->y[i] > y1)
                        y1 = p->y[i];
                }
                cr_ /= p->n;
                cg_ /= p->n;
                cb_ /= p->n;
                float hi = fmaxf(cr_, fmaxf(cg_, cb_)), lo = fminf(cr_, fminf(cg_, cb_));
                if (hi - lo >= 6) {
                    fx->las.r += cr_;
                    fx->las.g += cg_;
                    fx->las.b += cb_;
                    fx->las.nc++;
                }
                if (pass2 == 0 && !(hi >= 28 && hi - lo <= 6 && fmaxf(x1 - x0, y1 - y0) >= 40))
                    continue;
                for (int i = 0; i < p->n; i++) {
                    double x = p->x[i], y = p->y[i];
                    fx->las.sx += x;
                    fx->las.sy += y;
                    fx->las.sxx += x * x;
                    fx->las.sxy += x * y;
                    fx->las.syy += y * y;
                    fx->las.n++;
                    if (p->z[i] > fx->las.z)
                        fx->las.z = p->z[i];
                    fx->las.iw += p->iw[i];
                }
            }
            if (fx->las.n < 3)
                continue;
            fx->las.mx = (float)(fx->las.sx / fx->las.n);
            fx->las.my = (float)(fx->las.sy / fx->las.n);
            double cxx = fx->las.sxx / fx->las.n - (double)fx->las.mx * fx->las.mx,
                   cxy = fx->las.sxy / fx->las.n - (double)fx->las.mx * fx->las.my,
                   cyy = fx->las.syy / fx->las.n - (double)fx->las.my * fx->las.my, ang = 0.5 * atan2(2 * cxy, cxx - cyy);
            fx->las.dx = (float)cos(ang);
            fx->las.dy = (float)sin(ang);
            fx->las.tmin = 1e9f;
            fx->las.tmax = -1e9f;
            for (int k = 0; k < npolys; k++) {
                const Poly *p = &polys[k];
                if (((p->tex >> 26) & 7) != 1 || p->tex != 0x45231bda || ((p->attr >> 4) & 3) == 3)
                    continue;
                float cr_ = 0, cg_ = 0, cb_ = 0, x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
                for (int i = 0; i < p->n; i++) {
                    cr_ += p->r[i];
                    cg_ += p->g[i];
                    cb_ += p->b[i];
                    if (p->x[i] < x0)
                        x0 = p->x[i];
                    if (p->x[i] > x1)
                        x1 = p->x[i];
                    if (p->y[i] < y0)
                        y0 = p->y[i];
                    if (p->y[i] > y1)
                        y1 = p->y[i];
                }
                cr_ /= p->n;
                cg_ /= p->n;
                cb_ /= p->n;
                float hi = fmaxf(cr_, fmaxf(cg_, cb_)), lo = fminf(cr_, fminf(cg_, cb_));
                if (pass2 == 0 && !(hi >= 28 && hi - lo <= 6 && fmaxf(x1 - x0, y1 - y0) >= 40))
                    continue;
                for (int i = 0; i < p->n; i++) {
                    float t = (p->x[i] - fx->las.mx) * fx->las.dx + (p->y[i] - fx->las.my) * fx->las.dy;
                    if (t < fx->las.tmin)
                        fx->las.tmin = t;
                    if (t > fx->las.tmax)
                        fx->las.tmax = t;
                }
            }
            fx->laser_on = fx->las.tmax - fx->las.tmin > 110; /* shorter than that: sparkles, not a beam */
        }
    }
}

int fx_portal_poly(GxFx *fx, const Poly *p, uint32_t tcrc, int cok) {
    int pa = (p->attr >> 16) & 31, fmt = (p->tex >> 26) & 7;
    int is_beam = (cok && tcrc == 0xac7642ceu) || p->tex == 0x25b34280u;
    int is_pad = (cok && tcrc == 0x2812a945u) || p->tex == 0x25234880u;
    if (fmt == 1 && !pc_gx_narrow && (is_beam || is_pad)) { /* replaced by a soft glowing pad, rings and a beam of light (see below) */
        int w = is_beam;
        float pa_ = (float)pa / 31.0f;
        for (int i = 0; i < p->n; i++) {
            if (!fx->ptl[w].n) {
                fx->ptl[w].x0 = fx->ptl[w].x1 = p->x[i];
                fx->ptl[w].y0 = fx->ptl[w].y1 = p->y[i];
                fx->ptl[w].z = p->z[i];
                fx->ptl[w].vlo[0] = fx->ptl[w].vhi[0] = p->vx[i];
                fx->ptl[w].vlo[1] = fx->ptl[w].vhi[1] = p->vy[i];
                fx->ptl[w].vlo[2] = fx->ptl[w].vhi[2] = p->vz[i];
            }
            if (p->x[i] < fx->ptl[w].x0)
                fx->ptl[w].x0 = p->x[i];
            if (p->x[i] > fx->ptl[w].x1)
                fx->ptl[w].x1 = p->x[i];
            if (p->y[i] < fx->ptl[w].y0)
                fx->ptl[w].y0 = p->y[i];
            if (p->y[i] > fx->ptl[w].y1)
                fx->ptl[w].y1 = p->y[i];
            if (p->z[i] > fx->ptl[w].z)
                fx->ptl[w].z = p->z[i];
            if (!fx->ptl[w].zp[4] || p->z[i] > fx->ptl[w].zp[4])
                fx->ptl[w].zp[4] = p->z[i];
            if (!fx->ptl[w].zp[3] || p->z[i] < fx->ptl[w].zp[3])
                fx->ptl[w].zp[3] = p->z[i];
            float v3[3] = {p->vx[i], p->vy[i], p->vz[i]};
            for (int a = 0; a < 3; a++) {
                if (v3[a] < fx->ptl[w].vlo[a])
                    fx->ptl[w].vlo[a] = v3[a];
                if (v3[a] > fx->ptl[w].vhi[a])
                    fx->ptl[w].vhi[a] = v3[a];
            }
            fx->ptl[w].iw += p->iw[i];
            fx->ptl[w].n++;
            {
                double x = p->x[i], y = p->y[i], z = p->z[i], q = p->iw[i], *m = fx->ptl[w].m;
                m[0] += 1;
                m[1] += x;
                m[2] += y;
                m[3] += x * x;
                m[4] += x * y;
                m[5] += y * y;
                m[6] += z;
                m[7] += x * z;
                m[8] += y * z;
                m[9] += q;
                m[10] += x * q;
                m[11] += y * q;
            }
        }
        if (pa_ > fx->ptl[w].pa)
            fx->ptl[w].pa = pa_;
        return 1;
    }
    return 0;
}

void fx_crystal_poly(GxFx *fx, const Poly *p) {
    int pa = (p->attr >> 16) & 31, pmode = (p->attr >> 4) & 3, fmt = (p->tex >> 26) & 7;
    if (pc_gx_narrow && fmt == 0 && pmode != 3 && pa == 31 &&
        fx->ngem_a <
            8) { /* the boss arena's crystals are plain coloured polygons: those of one crystal are gathered by overlap and get the gem halo below */
        float lo = 99, hi = 0;
        for (int i = 0; i < p->n; i++) {
            float r = p->r[i], g = p->g[i], b = p->b[i];
            hi = fmaxf(hi, fmaxf(r, fmaxf(g, b)));
            lo = fminf(lo, fminf(r, fminf(g, b)));
        }
        if (hi >= 24 && hi - lo >= 12) {
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, zz = -2, wi = 0, r = 0, g = 0, b = 0;
            for (int i = 0; i < p->n; i++) {
                if (p->x[i] < x0)
                    x0 = p->x[i];
                if (p->x[i] > x1)
                    x1 = p->x[i];
                if (p->y[i] < y0)
                    y0 = p->y[i];
                if (p->y[i] > y1)
                    y1 = p->y[i];
                if (p->z[i] > zz)
                    zz = p->z[i];
                wi += p->iw[i];
                r += p->r[i];
                g += p->g[i];
                b += p->b[i];
            }
            int c = -1;
            for (int q = 0; q < fx->ngem_a; q++)
                if (x0 <= fx->agem[q].x1 + 8 && x1 >= fx->agem[q].x0 - 8 && y0 <= fx->agem[q].y1 + 8 && y1 >= fx->agem[q].y0 - 8) {
                    c = q;
                    break;
                }
            if (c < 0) {
                c = fx->ngem_a++;
                memset(&fx->agem[c], 0, sizeof fx->agem[c]);
                fx->agem[c].x0 = x0;
                fx->agem[c].x1 = x1;
                fx->agem[c].y0 = y0;
                fx->agem[c].y1 = y1;
                fx->agem[c].z = zz;
            }
            if (x0 < fx->agem[c].x0)
                fx->agem[c].x0 = x0;
            if (x1 > fx->agem[c].x1)
                fx->agem[c].x1 = x1;
            if (y0 < fx->agem[c].y0)
                fx->agem[c].y0 = y0;
            if (y1 > fx->agem[c].y1)
                fx->agem[c].y1 = y1;
            if (zz > fx->agem[c].z)
                fx->agem[c].z = zz;
            fx->agem[c].iw += wi;
            fx->agem[c].r += r;
            fx->agem[c].g += g;
            fx->agem[c].b += b;
            fx->agem[c].nv += p->n;
            fx->agem[c].n++;
        }
    }
}

/* a glow texture (light > 0, not drawn) or a flame (light < 0, drawn as usual): not drawn, its place becomes a light; the triangles of one quad are merged by overlap */
int fx_light_poly(GxFx *fx, const Poly *p, const GlMat *mat, float pxw) {
    if (!(mat && mat->light != 0))
        return 0;
    int pa = (p->attr >> 16) & 31;

    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int i = 0; i < p->n; i++) {
        if (p->x[i] < x0)
            x0 = p->x[i];
        if (p->x[i] > x1)
            x1 = p->x[i];
        if (p->y[i] < y0)
            y0 = p->y[i];
        if (p->y[i] > y1)
            y1 = p->y[i];
    }
    if (x1 < -30 || x0 > pxw + 30 || y1 < -30 || y0 > (float)H + 30) {
        return mat->light > 0;
    } /* off screen: no light (the flame is still drawn) */
    int c = -1;
    for (int q = 0; q < fx->ntorch; q++)
        if (x0 <= fx->torch[q].sx1 + 2 && x1 >= fx->torch[q].sx0 - 2 && y0 <= fx->torch[q].sy1 + 2 && y1 >= fx->torch[q].sy0 - 2) {
            c = q;
            break;
        }
    if (c < 0 && fx->ntorch < 16) {
        c = fx->ntorch++;
        fx->torch[c].sx0 = x0;
        fx->torch[c].sx1 = x1;
        fx->torch[c].sy0 = y0;
        fx->torch[c].sy1 = y1;
        for (int a = 0; a < 3; a++) {
            fx->torch[c].vlo[a] = 1e9f;
            fx->torch[c].vhi[a] = -1e9f;
        }
        fx->torch[c].zz = -2;
        fx->torch[c].iw = 0;
        fx->torch[c].r = fx->torch[c].g = fx->torch[c].b = 0;
        fx->torch[c].nv = 0;
        fx->torch[c].str = 0;
        fx->torch[c].glowq = 0;
        fx->torch[c].star = mat->blue == 3;
    }
    if (c >= 0) {
        if (x0 < fx->torch[c].sx0)
            fx->torch[c].sx0 = x0;
        if (x1 > fx->torch[c].sx1)
            fx->torch[c].sx1 = x1;
        if (y0 < fx->torch[c].sy0)
            fx->torch[c].sy0 = y0;
        if (y1 > fx->torch[c].sy1)
            fx->torch[c].sy1 = y1;
        for (int i = 0; i < p->n; i++) {
            float v3[3] = {p->vx[i], p->vy[i], p->vz[i]};
            for (int a = 0; a < 3; a++) {
                if (v3[a] < fx->torch[c].vlo[a])
                    fx->torch[c].vlo[a] = v3[a];
                if (v3[a] > fx->torch[c].vhi[a])
                    fx->torch[c].vhi[a] = v3[a];
            }
            if (p->z[i] > fx->torch[c].zz)
                fx->torch[c].zz = p->z[i];
            fx->torch[c].iw += p->iw[i];
            fx->torch[c].r += p->r[i];
            fx->torch[c].g += p->g[i];
            fx->torch[c].b += p->b[i];
            fx->torch[c].nv++;
        }
        float st = fabsf(mat->light) *
                   ((float)pa / 31.0f); /* an object aura ignores the game's stepped alpha pulse: it pulses smoothly on its own */
        if (st > fx->torch[c].str)
            fx->torch[c].str = st;
        if (mat->light > 0 && !mat->blue)
            fx->torch[c].glowq = 1;
    }
    return mat->light > 0;
}

void fx_gem_poly(GxFx *fx, const Poly *p, const GlMat *mat, int bpass) {
    if (mat && mat->spec > 1.0f &&
        (bpass == 0 || bpass == 2)) { /* gem polygon: group the polygons of one gem into a cluster (halo quad below) */
        float cx = 0, cy = 0, cz = -2, cw = 0, r = 0, g = 0, b = 0, x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (int i = 0; i < p->n; i++) {
            cx += p->x[i];
            cy += p->y[i];
            if (p->z[i] > cz)
                cz = p->z[i];
            cw += p->iw[i];
            r += p->r[i];
            g += p->g[i];
            b += p->b[i];
            if (p->x[i] < x0)
                x0 = p->x[i];
            if (p->x[i] > x1)
                x1 = p->x[i];
            if (p->y[i] < y0)
                y0 = p->y[i];
            if (p->y[i] > y1)
                y1 = p->y[i];
        }
        cx /= p->n;
        cy /= p->n;
        cw /= p->n;
        r /= p->n;
        g /= p->n;
        b /= p->n;
        int c = -1;
        for (int q = 0; q < fx->ngem; q++)
            if (fabsf(fx->gem[q].cx - cx) < 14 && fabsf(fx->gem[q].cy - cy) < 14) {
                c = q;
                break;
            }
        if (c < 0 && fx->ngem < 48) {
            c = fx->ngem++;
            fx->gem[c].cx = cx;
            fx->gem[c].cy = cy;
            fx->gem[c].x0 = x0;
            fx->gem[c].x1 = x1;
            fx->gem[c].y0 = y0;
            fx->gem[c].y1 = y1;
            fx->gem[c].z = cz;
            fx->gem[c].iw = cw;
            fx->gem[c].n = 0;
            fx->gem[c].r = fx->gem[c].g = fx->gem[c].b = 0;
            fx->gem[c].scale = 0;
            fx->gem[c].pa = 0;
            fx->gem[c].star = 0;
        }
        if (c >= 0) {
            fx->gem[c].n++;
            fx->gem[c].r += r;
            fx->gem[c].g += g;
            fx->gem[c].b += b;
            if (x0 < fx->gem[c].x0)
                fx->gem[c].x0 = x0;
            if (x1 > fx->gem[c].x1)
                fx->gem[c].x1 = x1;
            if (y0 < fx->gem[c].y0)
                fx->gem[c].y0 = y0;
            if (y1 > fx->gem[c].y1)
                fx->gem[c].y1 = y1;
            if (cz > fx->gem[c].z)
                fx->gem[c].z = cz;
        }
    }
}

/* the gathered crystals become halos like the gems', brighter by phase and hit */
static void crystal_halos(GxFx *fx, float pxw) {
    for (int q = 0; q < fx->ngem_a && fx->ngem < 46; q++)
        if (fx->agem[q].n >= 6 &&
            fx->agem[q].x1 >
                fx->agem[q].x0 +
                    6) { /* gathered crystals: entries like a gem, the halo is drawn below. Only the part inside the picture counts (a crystal reaches across the seam
                                                                                                                      into the other camera's picture), and a tall crystal is not given a tall halo */
            float x0 = fmaxf(fx->agem[q].x0, 0), x1 = fminf(fx->agem[q].x1, pxw), y0 = fmaxf(fx->agem[q].y0, 0),
                  y1 = fminf(fx->agem[q].y1, (float)H);
            if (x1 <= x0 + 4 || y1 <= y0 + 4)
                continue;
            float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1), hw = 0.5f * (x1 - x0), hh = fminf(0.5f * (y1 - y0), 1.4f * hw),
                  hw2 = fminf(hw, 1.4f * hh);
            static int phase_t[2], hit_t[2];
            static unsigned last_f;
            int side =
                cx <
                pxw *
                    0.5f; /* a crystal is lit while its phase is active (the sparkles of the game circle it), brighter while the laser hits it */
            if (pc_frame != last_f) {
                last_f = pc_frame;
                for (int k2 = 0; k2 < 2; k2++) {
                    if (phase_t[k2] > 0)
                        phase_t[k2]--;
                    if (hit_t[k2] > 0)
                        hit_t[k2]--;
                }
            }
            for (int e2 = 0; e2 < fx->nspk; e2++)
                if (fx->spk[e2][0] > x0 - 30 && fx->spk[e2][0] < x1 + 30 && fx->spk[e2][1] > y0 - 30 && fx->spk[e2][1] < y1 + 30) {
                    phase_t[side] = 30;
                    break;
                }
            if (fx->laser_on)
                for (int e2 = 0; e2 < 2; e2++) {
                    float t = e2 ? fx->las.tmax : fx->las.tmin, ex = fx->las.mx + fx->las.dx * t, ey = fx->las.my + fx->las.dy * t;
                    if (hypotf(ex - cx, ey - cy) < 70)
                        hit_t[side] = 12;
                }
            int hit = hit_t[side] > 0, active = hit || phase_t[side] > 0;
            {
                static FILE *cf;
                static unsigned cn;
                if (pc_diag() && !cf && cn == 0) {
                    cf = pc_trace_open("crystal_trace.txt");
                    cn = 1;
                }
                if (cf && cn < 3000 && pc_frame % 10 == 0) {
                    cn++;
                    fprintf(cf, "f%u crystal %s at %.0f,%.0f sparkles %d laser %d -> %s\n", pc_frame, side ? "left" : "right", cx, cy,
                            fx->nspk, fx->laser_on,
                            hit      ? "HIT"
                            : active ? "phase"
                                     : "dim");
                    fflush(cf);
                }
            }
            for (int part = 0; part < (hit ? 2 : 1);
                 part++) { /* the halo, and for the lit one two smaller ones stacked in the middle: a bright core */
                int c = fx->ngem++;
                float f = part == 0 ? 1.0f : part == 1 ? 0.55f : 0.3f;
                fx->gem[c].cx = cx;
                fx->gem[c].cy = cy;
                fx->gem[c].x0 = cx - hw2 * f;
                fx->gem[c].x1 = cx + hw2 * f;
                fx->gem[c].y0 = cy - hh * f;
                fx->gem[c].y1 = cy + hh * f;
                fx->gem[c].z = fx->agem[q].z;
                fx->gem[c].iw = fx->agem[q].iw / fx->agem[q].nv;
                fx->gem[c].r = fx->agem[q].r / fx->agem[q].nv * fx->agem[q].n;
                fx->gem[c].g = fx->agem[q].g / fx->agem[q].nv * fx->agem[q].n;
                fx->gem[c].b = fx->agem[q].b / fx->agem[q].nv * fx->agem[q].n;
                fx->gem[c].n = fx->agem[q].n;
                fx->gem[c].scale = 0;
                fx->gem[c].pa = hit ? -1 : active ? -3 : -2;
                fx->gem[c].star = 0;
            }
        }
    if (pc_env->trace_gem && fx->ngem) {
        static unsigned n;
        if (n++ % 20 == 0) {
            fprintf(stderr, "[gem] f%u", pc_frame);
            for (int q = 0; q < fx->ngem; q++)
                fprintf(stderr, " (%.0f,%.0f n%d rgb %.0f %.0f %.0f)", fx->gem[q].cx, fx->gem[q].cy, fx->gem[q].n,
                        fx->gem[q].r / fx->gem[q].n, fx->gem[q].g / fx->gem[q].n, fx->gem[q].b / fx->gem[q].n);
            fputc('\n', stderr);
        }
    }
}

/* each torch's glow quads become one halo, and it keeps its own flicker */
static void torch_halos(GxFx *fx) {
    for (int q = 0; q < fx->ntorch; q++) { /* merged glow quads -> light + halo entry */
        fx->torch[q].cx = 0.5f * (fx->torch[q].sx0 + fx->torch[q].sx1);
        fx->torch[q].cy = 0.5f * (fx->torch[q].sy0 + fx->torch[q].sy1);
        fx->torch[q].vx = 0.5f * (fx->torch[q].vlo[0] + fx->torch[q].vhi[0]);
        fx->torch[q].vy = 0.5f * (fx->torch[q].vlo[1] + fx->torch[q].vhi[1]);
        fx->torch[q].vz = 0.5f * (fx->torch[q].vlo[2] + fx->torch[q].vhi[2]);
        fx->torch[q].rv = 0.5f * fmaxf(fx->torch[q].vhi[0] - fx->torch[q].vlo[0], fx->torch[q].vhi[1] - fx->torch[q].vlo[1]);
        if (!fx->torch[q].glowq) {
            const float K = fx->torch[q].star ? 0.6f : 3.4f;
            float hx = 0.5f * (fx->torch[q].sx1 - fx->torch[q].sx0) * K,
                  hy = 0.5f * (fx->torch[q].sy1 - fx->torch[q].sy0) *
                       K; /* no glow quad of its own (far or small torches): the flame stands in */
            fx->torch[q].sx0 = fx->torch[q].cx - hx;
            fx->torch[q].sx1 = fx->torch[q].cx + hx;
            fx->torch[q].sy0 = fx->torch[q].cy - hy;
            fx->torch[q].sy1 = fx->torch[q].cy + hy;
            fx->torch[q].rv *= K;
            fx->torch[q].zz += 0.002f;
        }
        int gi = fx->ngem < 48 ? fx->ngem++ : -1;
        fx->torch[q].gi = gi;
        if (gi < 0) {
            fx->torch[q].gi = 0;
            continue;
        }
        float n = (float)fx->torch[q].nv, r = fx->torch[q].r / n, g = fx->torch[q].g / n, b = fx->torch[q].b / n,
              mx = fmaxf(r, fmaxf(g, b));
        if (mx < 1)
            mx = 1;
        float k = 31.0f / mx;
        fx->gem[gi].cx = fx->torch[q].cx;
        fx->gem[gi].cy = fx->torch[q].cy;
        fx->gem[gi].x0 = fx->torch[q].sx0;
        fx->gem[gi].x1 = fx->torch[q].sx1;
        fx->gem[gi].y0 = fx->torch[q].sy0;
        fx->gem[gi].y1 = fx->torch[q].sy1;
        fx->gem[gi].z = fx->torch[q].zz;
        fx->gem[gi].iw = fx->torch[q].iw / n;
        fx->gem[gi].n = 1;
        fx->gem[gi].r = fminf(31, r * k);
        fx->gem[gi].g = fminf(31, g * k);
        fx->gem[gi].b = fminf(31, b * k);
        fx->gem[gi].scale = (float)q + 1;
        fx->gem[gi].pa = fx->torch[q].str;
        fx->gem[gi].star = fx->torch[q].star;
    }
    static struct {
        float cx, cy, ph, mn;
    } trk[2][16];
    static int ntrk[2], tcur;
    static unsigned phase_n;
    {
        int prev = tcur, cur = tcur ^ 1;
        ntrk[cur] = 0; /* each torch keeps its own flicker phase from frame to frame (matched by where it is on the screen) */
        for (int q = 0; q < fx->ntorch; q++) {
            int m = -1;
            {
                float best = fx->torch[q].star ? 14.0f : 30.0f;
                for (int t = 0; t < ntrk[prev]; t++) {
                    float d = fmaxf(fabsf(trk[prev][t].cx - fx->torch[q].cx), fabsf(trk[prev][t].cy - fx->torch[q].cy));
                    if (d < best) {
                        best = d;
                        m = t;
                    }
                }
            }
            float ph = m >= 0 ? trk[prev][m].ph : 6.2832f * fmodf(0.618034f * (float)++phase_n, 1.0f);
            trk[cur][ntrk[cur]].cx = fx->torch[q].cx;
            trk[cur][ntrk[cur]].cy = fx->torch[q].cy;
            trk[cur][ntrk[cur]].ph = ph;
            {
                int gi = fx->torch[q].gi;
                float en = fmaxf(fx->gem[gi].x1 - fx->gem[gi].x0, fx->gem[gi].y1 - fx->gem[gi].y0), mn = en;
                if (fx->torch[q].star) {
                    if (m >= 0 && trk[prev][m].mn > 0)
                        mn = fminf(
                            trk[prev][m].mn * 1.004f,
                            en); /* a coin glint keeps the smallest size the ray quad had: it fades in place instead of growing with the rays */
                    float h = 0.5f * mn;
                    fx->gem[gi].x0 = fx->torch[q].cx - h;
                    fx->gem[gi].x1 = fx->torch[q].cx + h;
                    fx->gem[gi].y0 = fx->torch[q].cy - h;
                    fx->gem[gi].y1 = fx->torch[q].cy + h;
                }
                trk[cur][ntrk[cur]].mn = mn;
            }
            ntrk[cur]++;
            float t = (float)pc_frame;
            if (fx->torch[q].star) {
                float v = 0.5f + 0.5f * sinf(t * 0.085f + ph);
                v *= v;
                fx->flick[q] = 0.10f + 0.90f * v * v;
            } else
                fx->flick[q] =
                    1.0f + 0.10f * sinf(t * 0.23f + ph) + 0.07f * sinf(t * 0.61f + ph * 2.1f) + 0.05f * sinf(t * 1.70f + ph * 3.3f);
        }
        tcur = cur;
    }
    for (int q = 0; q < fx->ntorch && q < 16; q++) {
        fx->gem[fx->torch[q].gi].pa = fx->torch[q].str * fx->flick[q];
    }
}

static void draw_portal(GxFx *fx, GlBuild *out) {
    float pxw = out->pxw;
    static FxPortal ptl_last[2];
    static float psm[2];
    static unsigned psm_f;
    static int ptl_have;
    static float hold[2][2];
    static int hold_ok[2];
    static unsigned hold_f;
    {
        int present[2] = {
            fx->ptl[0].n >= 4,
            fx->ptl[1].n >=
                4}; /* the glow fades in and out by itself (slowly, smoothly) instead of following the game's stepped alpha: the last geometry is kept while it fades out */
        if (pc_frame != psm_f) {
            psm_f = pc_frame;
            for (int w2 = 0; w2 < 2; w2++) {
                float tg = present[w2] ? 1.0f : 0.0f;
                psm[w2] += (tg - psm[w2]) * (tg > psm[w2] ? 0.035f : 0.25f);
                if (psm[w2] < 0.003f)
                    psm[w2] = 0;
            }
        }
        for (int w2 = 0; w2 < 2; w2++)
            if (present[w2]) {
                pq_plane(fx->ptl[w2].m, fx->ptl[w2].m[6], fx->ptl[w2].m[7], fx->ptl[w2].m[8], fx->ptl[w2].zp);
                pq_plane(fx->ptl[w2].m, fx->ptl[w2].m[9], fx->ptl[w2].m[10], fx->ptl[w2].m[11], fx->ptl[w2].ip);
                ptl_last[w2] = fx->ptl[w2];
                ptl_have |= 1 << w2;
            }
        int hold_step = pc_frame != hold_f;
        hold_f = pc_frame;
        for (int w2 = 0; w2 < 2; w2++) {
            if (psm[w2] == 0 && !present[w2])
                hold_ok[w2] = 0;
            if (present[w2]) {
                float raw_cx = 0.5f * (fx->ptl[w2].x0 + fx->ptl[w2].x1), raw_cy = 0.5f * (fx->ptl[w2].y0 + fx->ptl[w2].y1),
                      cur[2] = {0.5f * (fx->ptl[w2].x1 - fx->ptl[w2].x0), 0.5f * (fx->ptl[w2].y1 - fx->ptl[w2].y0)};
                if (!hold_ok[w2]) {
                    hold_ok[w2] = 1;
                    memcpy(hold[w2], cur, sizeof cur);
                } else if (hold_step)
                    for (int k = 0; k < 2; k++)
                        hold[w2][k] += (cur[k] - hold[w2][k]) * 0.03f;
                float cx = raw_cx, cy = raw_cy;
                fx->ptl[w2].x0 = cx - hold[w2][0];
                fx->ptl[w2].x1 = cx + hold[w2][0];
                fx->ptl[w2].y0 = cy - hold[w2][1];
                fx->ptl[w2].y1 = cy + hold[w2][1];
                ptl_last[w2] = fx->ptl[w2];
            }
        }
        for (int w2 = 0; w2 < 2; w2++)
            if (!present[w2] && psm[w2] > 0 && (ptl_have >> w2 & 1))
                fx->ptl[w2] = ptl_last[w2];
    }
    if (fx->ptl[0].n >= 4 &&
        !pc_env
             ->noportal) { /* level start / end trigger: a soft glowing pad with expanding rings, a beam of light and rising motes (instead of the flat textured pad and strips) */
        static uint8_t padt[128 * 128 * 4], ringt[128 * 128 * 4], beamt[64 * 128 * 4], coret[64 * 128 * 4], dott[32 * 32 * 4];
        static int pinit;
        const uint64_t k0 = 0x504f52544c504144ull;
        if (!pinit) {
            pinit = 1;
            for (int y = 0; y < 128; y++)
                for (int x = 0; x < 128; x++) {
                    float dx = (x + 0.5f - 64) / 64.0f, dy = (y + 0.5f - 64) / 64.0f, d = sqrtf(dx * dx + dy * dy);
                    float edge = 1.0f - pq_smooth(0.50f, 1.0f, d);
                    float disc = expf(-d * d * 2.8f) * edge;
                    uint8_t *q = padt + (y * 128 + x) * 4;
                    q[0] = q[1] = q[2] = 255;
                    q[3] = (uint8_t)(fminf(1.0f, disc) * 255.0f);
                }
            for (int y = 0; y < 128; y++)
                for (int x = 0; x < 64; x++) {
                    float u = (x + 0.5f - 32) / 32.0f, v = (y + 0.5f) / 128.0f;
                    float edge_u = 1.0f - pq_smooth(0.50f, 1.0f, fabsf(u));
                    float g = expf(-u * u * 3.5f) * edge_u;
                    float vert = powf(v, 1.15f);
                    float streak = 0.88f + 0.12f * sinf(u * 8.0f + v * 4.0f) * sinf(v * 18.0f + u * 2.0f);
                    uint8_t *q = beamt + (y * 64 + x) * 4;
                    q[0] = q[1] = q[2] = 255;
                    q[3] = (uint8_t)(fminf(1.0f, g * vert * streak) * 255);
                    float edge_u2 = 1.0f - pq_smooth(0.40f, 1.0f, fabsf(u));
                    float g2 = expf(-u * u * 5.5f) * edge_u2;
                    float vert2 = powf(v, 1.05f);
                    float streak2 = 0.92f + 0.08f * sinf(u * 6.0f + v * 5.0f);
                    q = coret + (y * 64 + x) * 4;
                    q[0] = q[1] = q[2] = 255;
                    q[3] = (uint8_t)(fminf(1.0f, g2 * vert2 * streak2) * 255);
                }
            for (int y = 0; y < 32; y++)
                for (int x = 0; x < 32; x++) {
                    float dx = (x + 0.5f - 16) / 16, dy = (y + 0.5f - 16) / 16, d = sqrtf(dx * dx + dy * dy),
                          a = expf(-d * d * 5.0f) * (1 - pq_smooth(0.8f, 1.0f, d));
                    uint8_t *q = dott + (y * 32 + x) * 4;
                    q[0] = q[1] = q[2] = 255;
                    q[3] = (uint8_t)(a * 255);
                }
        }
        int tpad = glr_tex_find(k0);
        if (tpad < 0)
            tpad = glr_tex_add(k0, 128, 128, padt);
        int tring = glr_tex_find(k0 + 1);
        if (tring < 0)
            tring = glr_tex_add(k0 + 1, 128, 128, ringt);
        int tbeam = glr_tex_find(k0 + 2);
        if (tbeam < 0)
            tbeam = glr_tex_add(k0 + 2, 64, 128, beamt);
        int tcore = glr_tex_find(k0 + 4);
        if (tcore < 0)
            tcore = glr_tex_add(k0 + 4, 64, 128, coret);
        int tdot = glr_tex_find(k0 + 3);
        if (tdot < 0)
            tdot = glr_tex_add(k0 + 3, 32, 32, dott);
        float t = (float)pc_frame, st = psm[0] * psm[0] * (3 - 2 * psm[0]), stb = psm[1] * psm[1] * (3 - 2 * psm[1]);
        float pcy = 0.5f * (fx->ptl[0].y0 + fx->ptl[0].y1), phx = 0.5f * (fx->ptl[0].x1 - fx->ptl[0].x0),
              phy = 0.5f * (fx->ptl[0].y1 - fx->ptl[0].y0);
        float bphase = t * (6.2831853f / 120.0f);
        float pulse = 0.88f + 0.12f * sinf(bphase);
        float core_pulse = 0.86f + 0.14f * sinf(bphase);
        float flare_pulse = 0.90f + 0.10f * sinf(bphase);
        /* no pad: only the beam and a glow where it lands (below) */
        if (fx->ptl[1].n >= 4) {
            float bw = 0.5f * (fx->ptl[1].x1 - fx->ptl[1].x0);
            float target_bcx = 0.5f * (fx->ptl[1].x0 + fx->ptl[1].x1);
            static float hold_bcx;
            static int hold_bcx_ok;
            if (psm[1] == 0 && fx->ptl[1].n < 4)
                hold_bcx_ok = 0;
            if (!hold_bcx_ok) {
                hold_bcx = target_bcx;
                hold_bcx_ok = 1;
            } else {
                float dx = target_bcx - hold_bcx;
                if (fabsf(dx) > 1.5f)
                    hold_bcx += (dx > 0 ? (dx - 1.5f) : (dx + 1.5f));
            }
            float bcx = hold_bcx;
            static float hold_bf;
            static int hold_bf_ok;
            if (psm[0] == 0 && fx->ptl[0].n < 4)
                hold_bf_ok = 0;
            if (!hold_bf_ok) {
                hold_bf = pcy;
                hold_bf_ok = 1;
            } else {
                float dy = pcy - hold_bf;
                if (fabsf(dy) > 1.5f)
                    hold_bf += (dy > 0 ? (dy - 1.5f) : (dy + 1.5f));
            }
            float bot_floor = hold_bf, bot_beam = hold_bf + fmaxf(phy * 0.5f, 4.0f);
            float top = hold_bf - 210.0f, bhy = 0.5f * (bot_beam - top), bcy = 0.5f * (top + bot_beam);
            if (bhy > 4) {
                float flx = fmaxf(phx * 1.15f, bw * 1.8f), fly = fmaxf(phy * 1.15f, bw * 0.65f);
                pq_add(out->vb, &out->nv, out->bb, &out->nb, bcx, bot_floor, flx, fly, fx->ptl[0].zp, fx->ptl[0].ip, -0.006f, pxw, H, 12,
                       28, 31, tpad, 128, 128,
                       28 * fminf(st, stb) * flare_pulse); /* where the beam lands: the light flares smoothly into the pad */
                pq_add(out->vb, &out->nv, out->bb, &out->nb, bcx, bcy, bw * 1.15f, bhy, fx->ptl[1].zp, fx->ptl[1].ip, -0.0008f, pxw, H, 4,
                       24, 31, tbeam, 64, 128, 22 * stb * pulse);
                pq_add(out->vb, &out->nv, out->bb, &out->nb, bcx, bcy, bw * 0.65f, bhy, fx->ptl[1].zp, fx->ptl[1].ip, -0.0008f, pxw, H, 18,
                       30, 31, tcore, 64, 128, 28 * stb * core_pulse);
                for (int k = 0; k < 10; k++) {
                    static const float motes_period[4] = {180.0f, 150.0f, 210.0f, 240.0f};
                    float p_frames = motes_period[k % 4];
                    float ph = fmodf((t + k * 23.0f) / p_frames, 1.0f);
                    float mx = bcx + bw * 0.75f * sinf(k * 1.5708f + bphase * (1 + k % 2));
                    float my = bot_floor - ph * 2.0f * bhy * 0.88f;
                    float r = 1.3f + 0.4f * (k % 3);
                    float pa = sinf(3.14159265f * ph);
                    pa = pa * pa;
                    if (my > top)
                        pq_add(out->vb, &out->nv, out->bb, &out->nb, mx, my, r, r, fx->ptl[1].zp, fx->ptl[1].ip, -0.0008f, pxw, H, 18, 31,
                               31, tdot, 32, 32, 28 * stb * pa);
                }
            }
        }
    }
}

static void draw_laser(GxFx *fx, GlBuild *out) {
    float pxw = out->pxw;
    if (fx->laser_on) { /* a smooth beam along the laser's axis: a wide coloured glow, a thin bright core, and a halo at each end that lies inside the picture */
        double mx = fx->las.mx, my = fx->las.my, dx = fx->las.dx, dy = fx->las.dy;
        float tmin = fx->las.tmin, tmax = fx->las.tmax;
        if (tmax - tmin > 20) {
            static uint8_t ltex[2][128 * 128 * 4];
            static int linit;
            const uint64_t lkey[2] = {0x4c4153474c4f5731ull, 0x4c415343524f5731ull};
            if (!linit) {
                linit = 1;
                for (int c2 = 0; c2 < 2; c2++)
                    for (int y = 0; y < 128; y++)
                        for (int x = 0; x < 128; x++) {
                            float u = (x + 0.5f - 64) / 64, e = fminf(y, 127 - y) / 20.0f;
                            e = e > 1 ? 1 : e * e * (3 - 2 * e);
                            float a = (c2 ? expf(-u * u * 34) : expf(-u * u * 4.5f) * (1 - fabsf(u) * 0.35f)) * e;
                            uint8_t *q = ltex[c2] + (y * 128 + x) * 4;
                            q[0] = q[1] = q[2] = 255;
                            q[3] = (uint8_t)(fminf(1, a) * 255);
                        }
            }
            int lid[2];
            for (int c2 = 0; c2 < 2; c2++) {
                lid[c2] = glr_tex_find(lkey[c2]);
                if (lid[c2] < 0)
                    lid[c2] = glr_tex_add(lkey[c2], 128, 128, ltex[c2]);
            }
            float cr = fx->las.nc ? fx->las.r / fx->las.nc : 31, cg = fx->las.nc ? fx->las.g / fx->las.nc : 18,
                  cb = fx->las.nc ? fx->las.b / fx->las.nc : 18, mxc = fmaxf(cr, fmaxf(cg, cb));
            if (mxc < 1)
                mxc = 1;
            float kk = 31.0f / mxc;
            cr = fminf(31, cr * kk + 1);
            cg = fminf(31, cg * kk + 1);
            cb = fminf(31, cb * kk + 1);
            {
                float mn = fminf(cr, fminf(cg, cb));
                cr -= 0.7f * mn;
                cg -= 0.7f * mn;
                cb -= 0.7f * mn;
                float m2 = fmaxf(cr, fmaxf(cg, cb));
                if (m2 < 1)
                    m2 = 1;
                cr *= 31.0f / m2;
                cg *= 31.0f / m2;
                cb *= 31.0f / m2;
            } /* the vertex tint is washed out: back to a saturated colour */
            float w = fx->las.n ? (float)fx->las.n / fx->las.iw : 1.0f, z = fx->las.z - 0.0030f,
                  shim = 0.92f + 0.08f * sinf((float)pc_frame * 0.45f);
            float ax = (float)(mx + dx * tmin), ay = (float)(my + dy * tmin), bx = (float)(mx + dx * tmax), by = (float)(my + dy * tmax),
                  nx = (float)-dy, ny = (float)dx;
            static const float qs[6] = {-1, 1, 1, -1, 1, -1}, qt[6] = {0, 0, 1, 0, 1, 1};
            for (int c2 = 0; c2 < 2; c2++) {
                float hw = c2 ? 2.4f : 11.0f, r = c2 ? 31 : cr, g = c2 ? 29 : cg, b = c2 ? 29 : cb;
                GlrBatch *gb = &out->bb[out->nb++];
                memset(gb, 0, sizeof *gb);
                gb->first = out->nv;
                gb->count = 6;
                gb->tex = lid[c2];
                gb->tw = 128;
                gb->th = 128;
                gb->pmode = 0;
                gb->pass = 1;
                gb->palpha = (c2 ? 31.0f : 31.0f) * shim;
                gb->depth_write = 0;
                gb->wf = 0;
                gb->pid = -1;
                for (int j = 0; j < 6; j++) {
                    float px_ = (qt[j] ? bx : ax) + qs[j] * hw * nx, py_ = (qt[j] ? by : ay) + qs[j] * hw * ny;
                    GlrVtx *o = &out->vb[out->nv++];
                    o->x = (px_ * 2.0f / pxw - 1.0f) * w;
                    o->y = (py_ * 2.0f / H - 1.0f) * w;
                    o->z = z * w;
                    o->w = w;
                    o->r = r;
                    o->g = g;
                    o->b = b;
                    o->s = (qs[j] > 0 ? 128 : 0) * 16.0f;
                    o->t = (qt[j] ? 128 : 0) * 16.0f;
                    o->nx = o->ny = 0;
                    o->nz = 1;
                    o->vx = o->vy = o->vz = 0;
                }
            }
            for (int e = 0; e < 2 && fx->ngem < 48; e++) { /* an end that lies inside the picture: the beam's source or its impact */
                float ex = e ? bx : ax, ey = e ? by : ay;
                if (ex < 24 || ex > pxw - 24 || ey < 24 || ey > H - 24)
                    continue;
                int c = fx->ngem++;
                fx->gem[c].cx = ex;
                fx->gem[c].cy = ey;
                fx->gem[c].x0 = ex - 7;
                fx->gem[c].x1 = ex + 7;
                fx->gem[c].y0 = ey - 7;
                fx->gem[c].y1 = ey + 7;
                fx->gem[c].z = fx->las.z;
                fx->gem[c].iw = 1.0f / w;
                fx->gem[c].r = cr;
                fx->gem[c].g = cg;
                fx->gem[c].b = cb;
                fx->gem[c].n = 1;
                fx->gem[c].scale = 0;
                fx->gem[c].pa = 0;
                fx->gem[c].star = 0;
            }
        }
    }
}

static void draw_halos(GxFx *fx, GlBuild *out) {
    float pxw = out->pxw;
    if (fx->ngem &&
        !pc_env
             ->nogemglow) { /* soft coloured halo behind every gem: a radial gradient quad in the gem's colour, translucent, no depth write */
        static uint8_t gtex[128 * 128 * 4];
        static int ginit;
        const uint64_t gkey = 0x47454d474c4f5722ull;
        if (!ginit) {
            ginit = 1;
            for (int y = 0; y < 128; y++)
                for (int x = 0; x < 128; x++) {
                    float dx = (x + 0.5f - 64) / 64, dy = (y + 0.5f - 64) / 64, d = sqrtf(dx * dx + dy * dy), a = 1 - d;
                    a = a < 0 ? 0 : a * a * (3 - 2 * a);
                    uint8_t *q = gtex + (y * 128 + x) * 4;
                    q[0] = q[1] = q[2] = 255;
                    q[3] = (uint8_t)(a * 255);
                }
        }
        int gid = glr_tex_find(gkey);
        if (gid < 0)
            gid = glr_tex_add(gkey, 128, 128, gtex);
        static uint8_t stex[128 * 128 * 4];
        static int sinit;
        const uint64_t skey =
            0x53544152474c4e54ull; /* the four point star of a coin glint: two soft crossing beams and a small bright core */
        if (!sinit) {
            sinit = 1;
            for (int y = 0; y < 128; y++)
                for (int x = 0; x < 128; x++) {
                    float dx = (x + 0.5f - 64) / 64, dy = (y + 0.5f - 64) / 64, ax = fabsf(dx), ay = fabsf(dy);
                    float arm = fmaxf(expf(-ay * 26) * powf(fmaxf(1 - ax, 0), 2.4f), expf(-ax * 26) * powf(fmaxf(1 - ay, 0), 2.4f)),
                          core = expf(-(dx * dx + dy * dy) * 30), a = fminf(1.0f, arm * 0.95f + core * 0.9f);
                    uint8_t *q = stex + (y * 128 + x) * 4;
                    q[0] = q[1] = q[2] = 255;
                    q[3] = (uint8_t)(a * 255);
                }
        }
        int gid2 = glr_tex_find(skey);
        if (gid2 < 0)
            gid2 = glr_tex_add(skey, 128, 128, stex);
        for (int q2 = 0; q2 < fx->ngem * 2; q2++) {
            int q = q2 >> 1, core = q2 & 1;
            if (core && (fx->gem[q].scale <= 0 || fx->gem[q].star))
                continue; /* torches: the wide halo behind, and a small glow core in front of the flame */
            float R = 0.5f * fmaxf(fx->gem[q].x1 - fx->gem[q].x0, fx->gem[q].y1 - fx->gem[q].y0) *
                          (fx->gem[q].scale > 0
                               ? 0.85f * (0.94f + 0.06f * (fx->gem[q].pa / fmaxf(0.01f, fx->torch[(int)fx->gem[q].scale - 1].str)))
                               : 2.3f) +
                      2,
                  w = 1.0f / fx->gem[q].iw, z = fx->gem[q].scale > 0 ? fx->gem[q].z + 0.0004f : fx->gem[q].z - 0.0030f;
            if (core) {
                R *= 0.38f;
                z = fx->gem[q].z - 0.003f;
            }
            if (fx->gem[q].star) {
                R = 0.5f * fmaxf(fx->gem[q].x1 - fx->gem[q].x0, fx->gem[q].y1 - fx->gem[q].y0) + 1;
                z = fx->gem[q].z - 0.003f;
            } /* a coin glint: a star in front of the coin */
            float cr = fx->gem[q].r / fx->gem[q].n, cg = fx->gem[q].g / fx->gem[q].n, cb = fx->gem[q].b / fx->gem[q].n,
                  mx = fmaxf(cr, fmaxf(cg, cb));
            if (mx < 1)
                mx = 1;
            float k = 31.0f / mx;
            cr = fminf(31, cr * k + 1);
            cg = fminf(31, cg * k + 1);
            cb = fminf(31, cb * k + 1);
            if (fx->gem[q].star) {
                cr = 31;
                cg = 30;
                cb = 24;
            } /* warm white */ /* normalised to the brightest channel: the glow is as bright as the gem's hue allows */
            static const float qx[6] = {-1, 1, 1, -1, 1, -1}, qy[6] = {-1, -1, 1, -1, 1, 1};
            GlrBatch *gb = &out->bb[out->nb++];
            memset(gb, 0, sizeof *gb);
            gb->first = out->nv;
            gb->count = 6;
            gb->tex = fx->gem[q].star ? gid2 : gid;
            gb->tw = 128;
            gb->th = 128;
            gb->pmode = 0;
            gb->pass = 1;
            gb->palpha = fx->gem[q].star        ? fminf(31.0f, 30.0f * fx->gem[q].pa)
                         : core                 ? fminf(31.0f, 10.0f * fx->gem[q].pa)
                         : fx->gem[q].scale > 0 ? fminf(31.0f, 24.0f * fx->gem[q].pa)
                         : fx->gem[q].pa == -1  ? 20.0f
                         : fx->gem[q].pa == -3  ? 16.0f
                         : fx->gem[q].pa == -2  ? 3.0f
                                                : 20;
            gb->depth_write = 0;
            gb->wf = 0;
            gb->pid = (core || fx->gem[q].star) ? -3
                      : fx->gem[q].scale > 0    ? -2
                                                : -1; /* pid -1: no depth test (a gem often sits in a hollow of the scenery) */
            for (int j = 0; j < 6; j++) {
                float sx = 0.5f * (fx->gem[q].x0 + fx->gem[q].x1) + qx[j] * R, sy = 0.5f * (fx->gem[q].y0 + fx->gem[q].y1) + qy[j] * R;
                GlrVtx *o = &out->vb[out->nv++];
                o->x = (sx * 2.0f / pxw - 1.0f) * w;
                o->y = (sy * 2.0f / H - 1.0f) * w;
                o->z = z * w;
                o->w = w;
                o->r = cr;
                o->g = cg;
                o->b = cb;
                o->s = (qx[j] > 0 ? 128 : 0) * 16.0f;
                o->t = (qy[j] > 0 ? 128 : 0) * 16.0f;
                o->nx = o->ny = 0;
                o->nz = 1;
                o->vx = o->vy = o->vz = 0;
            }
        }
    }
}

static void order_batches(GlBuild *out, int nb_pre) {
    {
        int nb0 = 0;
        while (nb0 < nb_pre && out->bb[nb0].pass == 0)
            nb0++; /* the torch halos go right after the opaque batches: translucent flames and sprites blend over them */
        GlrBatch tmp[16], rest[100];
        int nh = 0, nr = 0;
        for (int i = nb_pre; i < out->nb; i++) {
            if (out->bb[i].pid == -2 && nh < 16)
                tmp[nh++] = out->bb[i];
            else if (nr < 100)
                rest[nr++] = out->bb[i];
        }
        if (nh) {
            memmove(&out->bb[nb0 + nh], &out->bb[nb0], (size_t)(nb_pre - nb0) * sizeof(GlrBatch));
            memcpy(&out->bb[nb0], tmp, (size_t)nh * sizeof(GlrBatch));
            memcpy(&out->bb[nb_pre + nh], rest, (size_t)nr * sizeof(GlrBatch));
            out->nb = nb_pre + nh + nr;
        }
    }
}

void fx_draw(GxFx *fx, GlBuild *out) {
    crystal_halos(fx, out->pxw);
    torch_halos(fx);
    int nb_pre = out->nb; /* the effects' batches follow */
    draw_portal(fx, out);
    draw_laser(fx, out);
    draw_halos(fx, out);
    order_batches(out, nb_pre);
}

void fx_point_lights(const GxFx *fx, GlrFrame *fr) {
    int m = 0;
    for (int q = 0; q < fx->ntorch && q < 16 && m < 8;
         q++) { /* point lights of the glow textures, in view space (the shader lights the scene with them) */
        float mx = fmaxf(fx->gem[fx->torch[q].gi].r, fmaxf(fx->gem[fx->torch[q].gi].g, fx->gem[fx->torch[q].gi].b));
        if (mx < 1)
            mx = 1;
        float st = fx->torch[q].str * fx->flick[q];
        fr->pl_pos[m][0] = fx->torch[q].vx;
        fr->pl_pos[m][1] = fx->torch[q].vy;
        fr->pl_pos[m][2] = fx->torch[q].vz + 0.3f * fx->torch[q].rv;
        fr->pl_pos[m][3] = fx->torch[q].rv * 1.7f;
        fr->pl_col[m][0] = fx->gem[fx->torch[q].gi].r / mx * st;
        fr->pl_col[m][1] = fx->gem[fx->torch[q].gi].g / mx * st;
        fr->pl_col[m][2] = fx->gem[fx->torch[q].gi].b / mx * st;
        fr->npl = ++m;
    }
}

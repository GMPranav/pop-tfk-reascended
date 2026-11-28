/* Lighting for the GPU renderer: the sun direction and its shadow map, and vertex normals rebuilt from the geometry. */
#include "gx_internal.h"

/* Sun shadow map: an orthographic view along the sun direction (fixed in view space, the same one the shading uses) that fits the part of the scene on screen:
   the frustum between the 2nd and 98th percentile of the polygon depths, its eight corners go to the light's axes. Nothing of the game's own geometry is needed. */
float gl_sun_texel = 0.03f;
float gl_sun[3] = {-0.45f, 0.70f, 0.55f};
static float gl_R[9], gl_T[3], gl_Lw[3];
static int gl_world; /* the level mesh's model-view (rotation, translation) and the sun in level axes: the shadow map is anchored there */
/* The sun is fixed in the level, not in the camera: the camera rotation (the model-view rotation most polygons of the frame share: the static level mesh) is tracked and
   the direction is calibrated at the first frame (or after a camera cut) as the default view space direction, then kept in the level's axes. */
void gl_update_sun(void) {
    int best = -1;
    for (int q = 0; q < n_rot; q++)
        if (best < 0 || rot_tab[q].n > rot_tab[best].n)
            best = q;
    float L0[3] = {-0.45f, 0.70f, 0.55f}, l0 = sqrtf(L0[0] * L0[0] + L0[1] * L0[1] + L0[2] * L0[2]);
    L0[0] /= l0;
    L0[1] /= l0;
    L0[2] /= l0;
    static float Lw[3], Rprev[9];
    static int cal;
    gl_world = 0;
    if (best < 0 || pc_env->suncam) {
        gl_sun[0] = L0[0];
        gl_sun[1] = L0[1];
        gl_sun[2] = L0[2];
        return;
    } /* PC_SUNCAM=1: the old camera fixed sun */
    const float *R = rot_tab[best].r;
    float dmax = 0;
    for (int j = 0; j < 9; j++) {
        float d = fabsf(R[j] - Rprev[j]);
        if (d > dmax)
            dmax = d;
    }
    if (!cal || dmax > 0.3f) {
        for (int j = 0; j < 3; j++)
            Lw[j] = L0[0] * R[j * 3 + 0] + L0[1] * R[j * 3 + 1] + L0[2] * R[j * 3 + 2];
        cal = 1;
    } /* L_world = L_view * R^T (R: row vector convention, orthonormal) */
    memcpy(Rprev, R, sizeof Rprev);
    memcpy(gl_R, R, sizeof gl_R);
    memcpy(gl_T, rot_tab[best].t, sizeof gl_T);
    memcpy(gl_Lw, Lw, sizeof gl_Lw);
    {
        float lw = sqrtf(Lw[0] * Lw[0] + Lw[1] * Lw[1] + Lw[2] * Lw[2]);
        if (lw > 1e-6f) {
            for (int j = 0; j < 3; j++)
                gl_Lw[j] /= lw;
            gl_world = 1;
        }
    }
    float v[3];
    for (int j = 0; j < 3; j++)
        v[j] = Lw[0] * R[0 * 3 + j] + Lw[1] * R[1 * 3 + j] + Lw[2] * R[2 * 3 + j];
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l < 1e-6f)
        return;
    gl_sun[0] = v[0] / l;
    gl_sun[1] = v[1] / l;
    gl_sun[2] = v[2] / l;
    if (pc_env->trace_sundir) {
        static unsigned cnt;
        if (cnt++ % 8 == 0)
            fprintf(stderr, "[sundir] f%u rotations %d best %d polys %d sun %.2f %.2f %.2f\n", pc_frame, n_rot, best, rot_tab[best].n,
                    gl_sun[0], gl_sun[1], gl_sun[2]);
    }
}
void gl_sun_matrix(float *m16) {
    static float ws[MAX_POLYS];
    int n = 0;
    for (int k = 0; k < npolys; k++) {
        const Poly *p = &polys[k];
        if (((p->attr >> 16) & 31) < 31)
            continue;
        float w = 0;
        for (int i = 0; i < p->n; i++)
            w += 1 / p->iw[i];
        w /= p->n;
        if (w > 0)
            ws[n++] = w;
    }
    float wlo = 1, whi = 100;
    if (n > 8) {
        for (int i = 1; i < n; i++) {
            float v = ws[i];
            int j = i - 1;
            while (j >= 0 && ws[j] > v) {
                ws[j + 1] = ws[j];
                j--;
            }
            ws[j + 1] = v;
        } /* insertion sort is fine at <= 4096 and nearly sorted frames */
        wlo = ws[0] * 0.9f;
        whi = ws[n - 1];
        float p98 = ws[n * 98 / 100];
        if (whi > p98 * 2.5f)
            whi = p98 * 2.5f;
        if (wlo < 0.5f)
            wlo = 0.5f;
        if (whi <= wlo)
            whi = wlo + 1;
    }
    const float *P = frame_proj.m;
    float px = fabsf(P[0]) > 1e-6f ? P[0] : 1, py = fabsf(P[5]) > 1e-6f ? P[5] : 1;
    float L[3] = {gl_sun[0], gl_sun[1], gl_sun[2]};
    float f[3] = {-L[0], -L[1], -L[2]}, up[3] = {0, 1, 0};
    float r[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]},
          rl = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    r[0] /= rl;
    r[1] /= rl;
    r[2] /= rl;
    float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (int c = 0; c < 8; c++) {
        float w = (c & 4) ? whi : wlo, x = ((c & 1) ? 1 : -1) * w / px, y = ((c & 2) ? 1 : -1) * w / py, z = -w;
        float v[3] = {x * r[0] + y * r[1] + z * r[2], x * u[0] + y * u[1] + z * u[2], x * f[0] + y * f[1] + z * f[2]};
        for (int a = 0; a < 3; a++) {
            if (v[a] < lo[a])
                lo[a] = v[a];
            if (v[a] > hi[a])
                hi[a] = v[a];
        }
    }
    if (gl_world && !pc_env->shadowview) {
        /* Anchored in the level: the frustum corners are taken to level axes (through the camera of the static mesh), measured on the sun's fixed axes there, the size is
           quantised to 1.2^k and the centre snapped to whole shadow texels, so neither the camera moving nor objects loading changes where a shadow lands in the map. */
        float Lw[3] = {gl_Lw[0], gl_Lw[1], gl_Lw[2]}, fw[3] = {-Lw[0], -Lw[1], -Lw[2]}, upw[3] = {0, 1, 0};
        float rw[3] = {fw[1] * upw[2] - fw[2] * upw[1], fw[2] * upw[0] - fw[0] * upw[2], fw[0] * upw[1] - fw[1] * upw[0]},
              rl2 = sqrtf(rw[0] * rw[0] + rw[1] * rw[1] + rw[2] * rw[2]);
        if (rl2 < 1e-4f) {
            upw[1] = 0;
            upw[2] = 1;
            rw[0] = fw[1] * upw[2] - fw[2] * upw[1];
            rw[1] = fw[2] * upw[0] - fw[0] * upw[2];
            rw[2] = fw[0] * upw[1] - fw[1] * upw[0];
            rl2 = sqrtf(rw[0] * rw[0] + rw[1] * rw[1] + rw[2] * rw[2]);
        }
        for (int j = 0; j < 3; j++)
            rw[j] /= rl2;
        float uw[3] = {rw[1] * fw[2] - rw[2] * fw[1], rw[2] * fw[0] - rw[0] * fw[2], rw[0] * fw[1] - rw[1] * fw[0]};
        const float *ax[3] = {rw, uw, fw};
        const float *R = gl_R, *T = gl_T;
        float Wm[3][3];
        for (int a = 0; a < 3; a++)
            for (int j = 0; j < 3; j++)
                Wm[a][j] = ax[a][0] * R[0 * 3 + j] + ax[a][1] * R[1 * 3 + j] + ax[a][2] * R[2 * 3 + j];
        float wl[3] = {1e30f, 1e30f, 1e30f}, wh[3] = {-1e30f, -1e30f, -1e30f};
        for (int c = 0; c < 8; c++) {
            float w = (c & 4) ? whi : wlo, vv[3] = {((c & 1) ? 1 : -1) * w / px, ((c & 2) ? 1 : -1) * w / py, -w};
            for (int a = 0; a < 3; a++) {
                float v = 0;
                for (int j = 0; j < 3; j++)
                    v += Wm[a][j] * (vv[j] - T[j]);
                if (v < wl[a])
                    wl[a] = v;
                if (v > wh[a])
                    wh[a] = v;
            }
        }
        float size[3], mid[3];
        static float cur[3]; /* extents only grow at once and shrink when clearly smaller (a 40 % margin): no stepping back and forth */
        for (int a = 0; a < 3; a++) {
            float sz = wh[a] - wl[a];
            sz *= a < 2 ? 1.3f : 4.0f;
            if (sz < 1.0f)
                sz = 1.0f; /* depth range very generous: casters clipped by it would make shadows vanish */
            float qs = expf(ceilf(logf(sz * 1.1f) / logf(1.2f)) * logf(1.2f));
            if (cur[a] <= 0 || sz > cur[a] || sz < cur[a] * 0.6f)
                cur[a] = qs;
            size[a] = cur[a];
            mid[a] = 0.5f * (wh[a] + wl[a]) + (a == 2 ? -0.30f * size[a] : 0);
            if (a < 2) {
                float texel = size[a] / 2048.0f;
                mid[a] = floorf(mid[a] / texel + 0.5f) * texel;
            }
            lo[a] = mid[a] - size[a] * 0.5f;
            hi[a] = mid[a] + size[a] * 0.5f;
        }
        gl_sun_texel = fmaxf(size[0], size[1]) / 2048.0f;
        float sc[3] = {2 / size[0], 2 / size[1], 2 / size[2]};
        memset(m16, 0, 16 * sizeof(float));
        for (int a = 0; a < 3; a++) {
            for (int j = 0; j < 3; j++)
                m16[j * 4 + a] = sc[a] * Wm[a][j];
            float tr = 0;
            for (int j = 0; j < 3; j++)
                tr += Wm[a][j] * T[j];
            m16[12 + a] = sc[a] * (-tr - lo[a]) - 1;
        }
        m16[15] = 1;
        return;
    }
    float padx = (hi[0] - lo[0]) * 0.12f, pady = (hi[1] - lo[1]) * 0.12f, ext = hi[2] - lo[2];
    lo[0] -= padx;
    hi[0] += padx;
    lo[1] -= pady;
    hi[1] += pady;
    lo[2] -= ext;
    hi[2] += ext * 0.3f; /* casters between the sun and the visible part count too; generous so no receiver falls outside the map */
    { /* stable bounds: grow at once, shrink slowly (otherwise the whole shadow pattern rescales and shadows pop when the depth range of the view changes) */
        static float slo[3], shi[3];
        static int have;
        if (!have) {
            for (int a = 0; a < 3; a++) {
                slo[a] = lo[a];
                shi[a] = hi[a];
            }
            have = 1;
        }
        for (int a = 0; a < 3; a++) {
            slo[a] = lo[a] < slo[a] ? lo[a] : slo[a] + (lo[a] - slo[a]) * 0.02f;
            shi[a] = hi[a] > shi[a] ? hi[a] : shi[a] + (hi[a] - shi[a]) * 0.02f;
            lo[a] = slo[a];
            hi[a] = shi[a];
        }
    }
    if (pc_env->trace_sun) {
        static unsigned cnt;
        if (cnt++ % 4 == 0)
            fprintf(stderr, "[sun] f%u n=%d w %.1f..%.1f lo %.1f %.1f %.1f hi %.1f %.1f %.1f\n", pc_frame, n, wlo, whi, lo[0], lo[1], lo[2],
                    hi[0], hi[1], hi[2]);
    }
    gl_sun_texel = fmaxf(hi[0] - lo[0], hi[1] - lo[1]) / 2048.0f;
    float sx = 2 / (hi[0] - lo[0]), sy = 2 / (hi[1] - lo[1]), sz = 2 / (hi[2] - lo[2]);
    memset(m16, 0, 16 * sizeof(float));
    m16[0] = sx * r[0];
    m16[1] = sy * u[0];
    m16[2] = sz * f[0];
    m16[4] = sx * r[1];
    m16[5] = sy * u[1];
    m16[6] = sz * f[1];
    m16[8] = sx * r[2];
    m16[9] = sy * u[2];
    m16[10] = sz * f[2];
    m16[12] = -lo[0] * sx - 1;
    m16[13] = -lo[1] * sy - 1;
    m16[14] = -lo[2] * sz - 1;
    m16[15] = 1;
}
float gl_light_strength = -1; /* 0 = off; Lighting / LightStrength in config.ini, PC_LIGHT=0..100 */
/* Normals for the GPU lighting: the game has none (all shading is baked), so they are rebuilt from the geometry in view space: the area weighted face normal of
   each polygon (Newell), smoothed over the vertices that share a position (hash on the quantised view position) unless the angle to the face is a crease. */
float gl_nrm[MAX_POLYS][MAX_VERTS][3];
/* position key for welding shared vertices: in level space when the camera of the static mesh is known (the vertices of the static mesh do not move there, so the
   grid cannot cut through them differently from frame to frame), else in view space; 1/16 unit cells */
static void weld_key(float x, float y, float z, int32_t *q) {
    float v[3] = {x, y, z};
    if (gl_world) {
        float d[3] = {x - gl_T[0], y - gl_T[1], z - gl_T[2]};
        for (int k = 0; k < 3; k++)
            v[k] = d[0] * gl_R[k * 3] + d[1] * gl_R[k * 3 + 1] + d[2] * gl_R[k * 3 + 2];
    }
    for (int k = 0; k < 3; k++)
        q[k] = (int32_t)floorf(v[k] * 16 + 0.5f);
}
void gl_normals(void) {
    enum { HS = 1 << 16 };
    static struct {
        int32_t k[3];
        float n[3];
        uint8_t used;
    } *ht;
    if (!ht)
        ht = (__typeof__(ht))calloc(HS, sizeof *ht);
    else
        memset(ht, 0, sizeof *ht * HS);
    static float fn[MAX_POLYS][3];
    for (int k = 0; k < npolys; k++) {
        const Poly *p = &polys[k];
        float nx = 0, ny = 0, nz = 0;
        for (int i = 0; i < p->n; i++) {
            int j = (i + 1) % p->n;
            nx += (p->vy[i] - p->vy[j]) * (p->vz[i] + p->vz[j]);
            ny += (p->vz[i] - p->vz[j]) * (p->vx[i] + p->vx[j]);
            nz += (p->vx[i] - p->vx[j]) * (p->vy[i] + p->vy[j]);
        }
        float cx = 0, cy = 0, cz = 0;
        for (int i = 0; i < p->n; i++) {
            cx += p->vx[i];
            cy += p->vy[i];
            cz += p->vz[i];
        }
        if (nx * cx + ny * cy + nz * cz > 0) {
            nx = -nx;
            ny = -ny;
            nz = -nz;
        } /* face the camera (at the origin of the view space), whatever the winding */
        fn[k][0] = nx;
        fn[k][1] = ny;
        fn[k][2] = nz;
        for (int i = 0; i < p->n; i++) {
            int32_t q[3];
            weld_key(p->vx[i], p->vy[i], p->vz[i], q);
            uint32_t h = ((uint32_t)q[0] * 73856093u ^ (uint32_t)q[1] * 19349663u ^ (uint32_t)q[2] * 83492791u) & (HS - 1);
            while (ht[h].used && (ht[h].k[0] != q[0] || ht[h].k[1] != q[1] || ht[h].k[2] != q[2]))
                h = (h + 1) & (HS - 1);
            if (!ht[h].used) {
                ht[h].used = 1;
                ht[h].k[0] = q[0];
                ht[h].k[1] = q[1];
                ht[h].k[2] = q[2];
            }
            ht[h].n[0] += nx;
            ht[h].n[1] += ny;
            ht[h].n[2] += nz;
        }
    }
    for (int k = 0; k < npolys; k++) {
        const Poly *p = &polys[k];
        float fl = sqrtf(fn[k][0] * fn[k][0] + fn[k][1] * fn[k][1] + fn[k][2] * fn[k][2]);
        if (fl < 1e-12f)
            fl = 1e-12f;
        float f0 = fn[k][0] / fl, f1 = fn[k][1] / fl, f2 = fn[k][2] / fl;
        for (int i = 0; i < p->n; i++) {
            int32_t q[3];
            weld_key(p->vx[i], p->vy[i], p->vz[i], q);
            uint32_t h = ((uint32_t)q[0] * 73856093u ^ (uint32_t)q[1] * 19349663u ^ (uint32_t)q[2] * 83492791u) & (HS - 1);
            while (ht[h].used && (ht[h].k[0] != q[0] || ht[h].k[1] != q[1] || ht[h].k[2] != q[2]))
                h = (h + 1) & (HS - 1);
            float sx = ht[h].n[0], sy = ht[h].n[1], sz = ht[h].n[2], sl = sqrtf(sx * sx + sy * sy + sz * sz);
            if (sl > 1e-12f && (sx * f0 + sy * f1 + sz * f2) / sl > 0.64f) {
                gl_nrm[k][i][0] = sx / sl;
                gl_nrm[k][i][1] = sy / sl;
                gl_nrm[k][i][2] = sz / sl;
            } /* within ~50 degrees: smooth */
            else {
                gl_nrm[k][i][0] = f0;
                gl_nrm[k][i][1] = f1;
                gl_nrm[k][i][2] = f2;
            }
        }
    }
}

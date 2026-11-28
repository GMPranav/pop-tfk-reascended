/* The GPU renderer: turns the frame's polygons into the vertex and batch lists glr.c draws. */
#include "gx_fx.h"

static int gl_aa = -1;
static float gl_baked = -1;
static float gl_ao_strength = -1, gl_ao_radius = 9, gl_shadow_strength = -1;

int fin_target; /* 1: finish_frame fills the held new frame (fin_front / fin_low) instead of the displayed one */
void finish_frame(
    void) { /* what render_band does after rasterizing: the front buffer and the 256x192 box-filtered copy for the 2D compositor */
    uint32_t *dfront = fin_target ? pool_front[fin_slot] : front_buf, *dlow = fin_target ? pool_low[fin_slot] : low_buf;
    pthread_mutex_lock(&fb_mtx);
    memcpy(dfront, frame_buf, (size_t)RW * RH * 4);
    if (fw == W * rs)
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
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
                dlow[y * W + x] = ((a / n) << 24) | (r << 16) | (g << 8) | b;
            }
    pthread_mutex_unlock(&fb_mtx);
}

int gl_reuse_normals; /* the halfway frame uses the lighting normals of the new frame (same polygon order): both renders light alike */
int render_gl(uint32_t col, float cz) {
    static GlrVtx *vb;
    static GlrBatch *bb;
    if (!vb) {
        vb = (GlrVtx *)malloc(sizeof(GlrVtx) * MAX_POLYS * 24);
        bb = (GlrBatch *)malloc(sizeof(GlrBatch) * (MAX_POLYS * 2 + 16));
    }
    glr_begin_frame();
    memset(gl_tcache, 0, sizeof gl_tcache);
    if (gl_light_strength < 0) {
        gl_light_strength = pc_cfg_int("Lighting", 1) ? pc_cfg_int("LightStrength", 80) / 100.0f : 0;
        if (pc_env->light)
            gl_light_strength = atoi(pc_env->light) / 100.0f;
    }
    if (gl_ao_strength < 0) {
        gl_ao_strength = pc_cfg_int("AmbientOcclusion", 1) ? pc_cfg_int("AOStrength", 80) / 100.0f : 0;
        if (pc_env->ao)
            gl_ao_strength = atoi(pc_env->ao) / 100.0f;
        if (pc_env->aoradius)
            gl_ao_radius = (float)atof(pc_env->aoradius);
    }
    if (gl_aa < 0) {
        gl_aa = pc_cfg_int("AntiAliasing", 1);
        if (pc_env->aa)
            gl_aa = atoi(pc_env->aa);
    }
    if (gl_baked < 0) {
        gl_baked = pc_cfg_int("BakedShading", 100) / 100.0f;
        if (pc_env->baked)
            gl_baked = atoi(pc_env->baked) / 100.0f;
    }
    if (gl_shadow_strength < 0) {
        gl_shadow_strength = pc_cfg_int("SunShadows", 0) ? pc_cfg_int("ShadowStrength", 70) / 100.0f : 0;
        if (pc_env->shadow)
            gl_shadow_strength = atoi(pc_env->shadow) / 100.0f;
    }
    struct timespec pt0, pt1;
    clock_gettime(CLOCK_MONOTONIC, &pt0);
    gl_update_sun();
    if ((gl_light_strength > 0 || gl_ao_strength > 0 || gl_shadow_strength > 0) && !gl_reuse_normals)
        gl_normals();
    clock_gettime(CLOCK_MONOTONIC, &pt1);
    {
        static double acc;
        static int cnt;
        acc += (pt1.tv_sec - pt0.tv_sec) * 1000.0 + (pt1.tv_nsec - pt0.tv_nsec) / 1e6;
        if (pc_env->perf && ++cnt == 60) {
            fprintf(stderr, "[perf] sun + normals %.2f ms\n", acc / cnt);
            acc = 0;
            cnt = 0;
        }
    }
    if (pc_env->trace_depth) {
        static int once;
        if (!once && pc_frame > 2600) {
            once = 1;
            for (int k = 0; k < npolys; k++) {
                const Poly *p = &polys[k];
                float cx = 0, cy = 0, cz = 0;
                for (int i = 0; i < p->n; i++) {
                    cx += p->vx[i];
                    cy += p->vy[i];
                    cz += p->vz[i];
                }
                cx /= p->n;
                cy /= p->n;
                cz /= p->n;
                {
                    float zs = 0, ws = 0, ys = 0;
                    for (int i = 0; i < p->n; i++) {
                        zs += p->z[i];
                        ws += 1 / p->iw[i];
                        ys += p->y[i];
                    }
                    fprintf(stderr, "[depth] %d dist %.1f vz %.1f n=%d fmt %u tg %u attr %08x z %.5f w %.1f y %.0f\n", k,
                            sqrtf(cx * cx + cy * cy + cz * cz), cz, p->n, (p->tex >> 26) & 7, (p->tex >> 30) & 3, p->attr, zs / p->n,
                            ws / p->n, ys / p->n);
                }
            }
        }
    }
    int nv = 0, nb = 0;
    float pxw = (float)(fw / rs);
    static GxFx fx;
    fx_begin(&fx);
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < npolys; k++) {
            const Poly *p = &polys[k];
            int pa = (p->attr >> 16) & 31, pmode = (p->attr >> 4) & 3, fmt = (p->tex >> 26) & 7, textured = (g_dcnt & 1) && fmt, bpass;
            if (pa == 0) { /* wireframe polygon (alpha 0): its edges, one DS pixel wide, in the vertex colour (the boss's laser) */
                if (pass != 0 || pmode == 3 || p->n < 2 || nv + 24 > MAX_POLYS * 24)
                    continue;
                int wpid = (p->attr >> 24) & 63, weq = !!(p->attr & 0x4000);
                GlrBatch *lb = nb ? &bb[nb - 1] : 0;
                if (!lb || lb->pass != 0 || lb->tex != -1 || lb->pid != wpid || lb->deshine != 0 || lb->spec != 0 || lb->lit != 0 ||
                    lb->wf != 0 || lb->pmode != 0 || lb->palpha != 31.0f || lb->depth_write != 1 || lb->depth_eq != weq || lb->tw != 8 ||
                    lb->th != 8) {
                    lb = &bb[nb++];
                    memset(lb, 0, sizeof *lb);
                    lb->first = nv;
                    lb->pid = wpid;
                    lb->tex = -1;
                    lb->tw = 8;
                    lb->th = 8;
                    lb->pass = 0;
                    lb->depth_write = 1;
                    lb->depth_eq = weq;
                    lb->palpha = 31.0f;
                }
                int ne = p->n == 2 ? 1 : p->n > 4 ? 4 : p->n;
                for (int e = 0; e < ne; e++) {
                    int i0 = e, i1 = (e + 1) % p->n;
                    float dx = p->x[i1] - p->x[i0], dy = p->y[i1] - p->y[i0], len = sqrtf(dx * dx + dy * dy);
                    if (len < 1e-3f) {
                        dx = 1;
                        dy = 0;
                        len = 1;
                    }
                    float hx = -dy / len * 0.7f, hy = dx / len * 0.7f, ox[4] = {p->x[i0] + hx, p->x[i0] - hx, p->x[i1] + hx, p->x[i1] - hx},
                          oy[4] = {p->y[i0] + hy, p->y[i0] - hy, p->y[i1] + hy, p->y[i1] - hy};
                    static const int tri[6] = {0, 1, 2, 2, 1, 3};
                    for (int j = 0; j < 6; j++) {
                        int q = tri[j], i = q < 2 ? i0 : i1;
                        float w = 1.0f / p->iw[i];
                        GlrVtx *o = &vb[nv++];
                        o->x = (ox[q] * 2.0f / pxw - 1.0f) * w;
                        o->y = (oy[q] * 2.0f / H - 1.0f) * w;
                        o->z = p->z[i] * w;
                        o->w = w;
                        o->r = fminf(31.0f, p->r[i]);
                        o->g = fminf(31.0f, p->g[i]);
                        o->b = fminf(31.0f, p->b[i]);
                        o->s = o->t = 0;
                        o->nx = o->ny = o->nz = 0;
                        o->vx = p->vx[i];
                        o->vy = p->vy[i];
                        o->vz = p->vz[i];
                    }
                    lb->count += 6;
                }
                continue;
            }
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
            int pid = (p->attr >> 24) & 63;
            if (pass == 1 && pa < 31 && pmode != 3 && pc_env->trace_transl) {
                static uint32_t seen[256][2];
                static int ns;
                int dup = 0;
                for (int q = 0; q < ns; q++)
                    if (seen[q][0] == p->tex && seen[q][1] == p->pltt)
                        dup = 1;
                if (!dup && ns < 256) {
                    seen[ns][0] = p->tex;
                    seen[ns][1] = p->pltt;
                    ns++;
                    fprintf(stderr, "[transl] f%u tex=%08x pltt=%x attr=%08x fmt %u alpha %d n=%d x %.0f y %.0f\n", pc_frame, p->tex,
                            p->pltt, p->attr, (p->tex >> 26) & 7, pa, p->n, p->x[0], p->y[0]);
                }
            }
            {
                static uint32_t skip[8];
                static int nskip = -1;
                if (nskip < 0) {
                    nskip = 0;
                    const char *e = pc_env->skiptex;
                    while (e && *e && nskip < 8) {
                        char *end;
                        skip[nskip++] = (uint32_t)strtoul(e, &end, 16);
                        e = *end == ',' ? end + 1 : end;
                        if (end == e - 0 && *end != ',')
                            break;
                    }
                }
                int sk = 0;
                for (int q = 0; q < nskip; q++)
                    if (p->tex == skip[q])
                        sk = 1;
                if (sk)
                    continue;
            } /* PC_SKIPTEX=hex,hex: do not draw polygons with these TEXIMAGE_PARAM words (debug) */
            if (pmode == 3) {
                if (pass == 0 || pc_env->noshadow)
                    continue;
                bpass = pid == 0 ? 3 : 4;
                textured = 0;
            } /* shadow volume polygons (the prince's drop shadow) */
            else if (pass == 0) {
                if (pa < 31)
                    continue;
                bpass = 0;
            } else if (pa < 31)
                bpass = 1;
            else if (textured && (fmt == 1 || fmt == 6 || (p->hd && p->hd->alpha)))
                bpass = 2;
            else
                continue;
            int tex = textured ? gl_texture_for(p) : -1, tw = 8 << ((p->tex >> 20) & 7), th = 8 << ((p->tex >> 23) & 7),
                wf = (p->tex >> 16) & 15;
            if (p->hd && wf &&
                ((p->tex >> 30) & 3) ==
                    0) { /* the texture coordinates stay inside the texture: clamp instead of wrapping (a linear HD sample at the edge would blend in the opposite edge: thin seams on coins, 4 quadrant medallions ...) */
                float s0 = 1e9f, s1 = -1e9f, t0 = 1e9f, t1 = -1e9f;
                for (int i = 0; i < p->n; i++) {
                    if (p->s[i] < s0)
                        s0 = p->s[i];
                    if (p->s[i] > s1)
                        s1 = p->s[i];
                    if (p->t[i] < t0)
                        t0 = p->t[i];
                    if (p->t[i] > t1)
                        t1 = p->t[i];
                }
                if (s0 >= -2.0f && s1 <= tw * 16.0f + 2.0f)
                    wf &= ~5;
                if (t0 >= -2.0f && t1 <= th * 16.0f + 2.0f)
                    wf &= ~10;
            }
            int lit = (gl_light_strength > 0 || gl_ao_strength > 0 || gl_shadow_strength > 0) && bpass == 0 &&
                      ((p->tex >> 30) & 3) != 1; /* scrolling backdrops (texgen 1) and translucent effects keep their look */
            if (lit && (fmt == 1 || fmt == 6 || (p->hd && p->hd->alpha)))
                lit = 2; /* sprite cards (the prince, leaves): lit and shadowed, but no ambient occlusion from or onto them */
            int cok;
            uint32_t tcrc = gl_poly_crc(p, &cok);
            if (fx_portal_poly(&fx, p, tcrc, cok))
                continue; /* replaced by the portal's glow */
            fx_crystal_poly(&fx, p);
            if (pc_gx_narrow && fmt == 1 && p->tex == 0x45231bda && !pc_env->nolaser)
                continue; /* the laser (replaced by the beam) and the sparkles around a crystal (replaced by its glow) */
            const GlMat *mat = gl_material_for(p);
            if (mat && mat->blue) {
                float r = 0, g = 0, b = 0;
                for (int i = 0; i < p->n; i++) {
                    r += p->r[i];
                    g += p->g[i];
                    b += p->b[i];
                }
                r /= p->n;
                g /= p->n;
                b /= p->n;
                if (mat->blue == 3 ? !(((p->tex >> 26) & 7) == 6) : !(b >= 24 && r <= 10 && g <= 12))
                    mat = 0;
            } /* only the blue-tinted polygons of this texture */
            if (mat && mat->hide && !(pc_gx_narrow && mat->crc == 0x65852b4f))
                continue; /* (the map's node discs share this texture with the boss arena's laser) */
            if (fmt == 6 && !pc_gx_narrow &&
                ((cok && (tcrc == 0x7df2cad9u || tcrc == 0x296aade3u || tcrc == 0x9f6949e9u)) || p->tex == 0x39b34680u ||
                 p->tex == 0x39231ad8u))
                continue; /* the coin starbursts (a collected coin's stars, the glint of idle coins): not drawn */
            const int emis = mat && mat->emit > 0;
            if (emis)
                lit = 0;
            if (fx_light_poly(&fx, p, mat, pxw))
                continue; /* a glow texture: only its light is drawn */
            fx_gem_poly(&fx, p, mat, bpass);
            if (mat && mat->crc == 0x548f144c) {
                int is_cap = 1;
                for (int i = 0; i < p->n; i++) {
                    if (p->s[i] <= 50.0f || p->s[i] >= 950.0f || p->t[i] <= 50.0f || p->t[i] >= 950.0f) {
                        is_cap = 0;
                        break;
                    }
                }
                if (is_cap)
                    continue;
            }
            float desh = mat ? mat->deshine : 0, spc = mat ? mat->spec : 0;
            int dw = bpass >= 3 ? 0 : bpass == 1 ? !!(p->attr & 0x800) : 1, eq = !!(p->attr & 0x4000);
            GlrBatch *lb = nb ? &bb[nb - 1] : 0;
            if (!lb || lb->pass != bpass || lb->tex != tex || lb->pid != pid || lb->deshine != desh || lb->spec != spc || lb->lit != lit ||
                lb->wf != wf || lb->pmode != pmode || lb->palpha != (float)pa || lb->depth_write != dw || lb->depth_eq != eq ||
                (tex >= 0 && (lb->tw != tw || lb->th != th))) {
                lb = &bb[nb++];
                lb->first = nv;
                lb->count = 0;
                lb->pid = pid;
                lb->deshine = desh;
                lb->spec = spc;
                lb->lit = lit;
                lb->tex = tex;
                lb->tw = tw;
                lb->th = th;
                lb->wf = wf;
                lb->pmode = pmode;
                lb->pass = bpass;
                lb->depth_write = dw;
                lb->depth_eq = eq;
                lb->palpha = (float)pa;
            }
            for (int v = 1; v + 1 < p->n; v++) {
                int idx[3] = {0, v, v + 1};
                for (int j = 0; j < 3; j++) {
                    int i = idx[j];
                    float w = 1.0f / p->iw[i];
                    GlrVtx *o = &vb[nv++];
                    o->x = (p->x[i] * 2.0f / pxw - 1.0f) * w;
                    o->y = (p->y[i] * 2.0f / H - 1.0f) * w;
                    o->z = p->z[i] * w;
                    o->w = w;
                    {
                        float mxc = fmaxf(p->r[i], fmaxf(p->g[i], p->b[i]));
                        float ek = emis ? 31.0f / fmaxf(mxc, 1.0f) : 1.0f;
                        o->r = fminf(31.0f, p->r[i] * ek);
                        o->g = fminf(31.0f, p->g[i] * ek);
                        o->b = fminf(31.0f, p->b[i] * ek);
                    }
                    if (pmode == 3 && pc_env->shadowdebug) {
                        o->r = 31;
                        o->g = 0;
                        o->b = 0;
                    }
                    o->s = p->s[i];
                    o->t = p->t[i];
                    o->nx = gl_nrm[k][i][0];
                    o->ny = gl_nrm[k][i][1];
                    o->nz = gl_nrm[k][i][2];
                    o->vx = p->vx[i];
                    o->vy = p->vy[i];
                    o->vz = p->vz[i];
                }
                lb->count += 3;
            }
        }
    if (pc_env->shadowdebug) {
        int n3 = 0, n4 = 0;
        for (int i = 0; i < nb; i++) {
            if (bb[i].pass == 3)
                n3 += bb[i].count / 3;
            if (bb[i].pass == 4)
                n4 += bb[i].count / 3;
        }
        static unsigned c;
        if (++c % 30 == 0)
            fprintf(stderr, "[shadow] f%u mask tris %d shadow tris %d swap %u\n", pc_frame, n3, n4, swap_param);
    }
    if (pc_env->shadowdebug2) {
        static int once;
        if (!once && pc_frame > 6700) {
            once = 1;
            for (int k = 0; k < npolys; k++) {
                const Poly *p = &polys[k];
                int pid = (p->attr >> 24) & 63, pm = (p->attr >> 4) & 3;
                float zmin = 9, zmax = -9, xmin = 999, xmax = -999, ymin = 999, ymax = -999;
                for (int i = 0; i < p->n; i++) {
                    if (p->z[i] < zmin)
                        zmin = p->z[i];
                    if (p->z[i] > zmax)
                        zmax = p->z[i];
                    if (p->x[i] < xmin)
                        xmin = p->x[i];
                    if (p->x[i] > xmax)
                        xmax = p->x[i];
                    if (p->y[i] < ymin)
                        ymin = p->y[i];
                    if (p->y[i] > ymax)
                        ymax = p->y[i];
                }
                if (pm == 3 || (xmax >= 80 && xmin <= 141 && ymax >= 133 && ymin <= 176 && xmax - xmin < 200))
                    fprintf(stderr, "[sh2] k=%d id=%d mode=%d n=%d z %.6f..%.6f x %.0f..%.0f y %.0f..%.0f attr %08x\n", k, pid, pm, p->n,
                            zmin, zmax, xmin, xmax, ymin, ymax, p->attr);
            }
        }
    }
    GlBuild build = {vb, bb, nv, nb, pxw};
    fx_draw(&fx, &build);
    nv = build.nv;
    nb = build.nb;
    GlrFrame f;
    memset(&f, 0, sizeof f);
    f.nv = nv;
    f.nb = nb;
    f.w = fw;
    f.h = RH;
    f.v = vb;
    f.b = bb;
    f.clear[0] = ((col >> 16) & 255) / 255.0f;
    f.clear[1] = ((col >> 8) & 255) / 255.0f;
    f.clear[2] = (col & 255) / 255.0f;
    f.clear[3] = (col >> 24) / 255.0f;
    f.clear_depth = (cz + 1) * 0.5f;
    memcpy(f.sun_dir, gl_sun, sizeof f.sun_dir);
    f.baked = gl_baked;
    f.aa = gl_aa;
    f.shadow = gl_shadow_strength;
    if (f.shadow > 0)
        gl_sun_matrix(f.sun_vp);
    f.sun_texel = gl_sun_texel;
    fx_point_lights(&fx, &f);
    memcpy(f.proj, frame_proj.m, sizeof f.proj);
    f.ao = gl_ao_strength;
    f.ao_radius = gl_ao_radius * rs;
    f.light = gl_light_strength;
    f.blend = !!(g_dcnt & 8);
    f.atest = !!(g_dcnt & 4);
    f.atref = (int)g_atref;
    f.out = frame_buf;
    struct timespec pt2, pt3;
    clock_gettime(CLOCK_MONOTONIC, &pt2);
    int gok = glr_render(&f);
    clock_gettime(CLOCK_MONOTONIC, &pt3);
    {
        static double acc, bacc;
        static int cnt;
        acc += (pt3.tv_sec - pt2.tv_sec) * 1000.0 + (pt3.tv_nsec - pt2.tv_nsec) / 1e6;
        bacc += (pt2.tv_sec - pt1.tv_sec) * 1000.0 + (pt2.tv_nsec - pt1.tv_nsec) / 1e6;
        if (pc_env->perf && ++cnt == 60) {
            fprintf(stderr, "[perf] batch build %.2f ms, glr_render call %.2f ms\n", bacc / cnt, acc / cnt);
            acc = bacc = 0;
            cnt = 0;
        }
    }
    if (!gok)
        return 0;
    if (pc_env->glcompare) { /* PC_GLCOMPARE=1: also run the software rasterizer (its result is used) and print how far the two differ */
        static uint32_t *tmp;
        static int dumped;
        size_t n = (size_t)RW * RH;
        if (!tmp)
            tmp = (uint32_t *)malloc((size_t)WIDE_W * 4 * RH * 4 + 16);
        memcpy(tmp, frame_buf, n * 4);
        render_bands(col, cz);
        double sum = 0;
        size_t big = 0;
        for (size_t i = 0; i < n; i++) {
            int d = 0;
            for (int s = 0; s < 24; s += 8) {
                int e = (int)((tmp[i] >> s) & 255) - (int)((frame_buf[i] >> s) & 255);
                if (e < 0)
                    e = -e;
                sum += e;
                if (e > d)
                    d = e;
            }
            if (d > 24)
                big++;
        }
        static unsigned cnt;
        if (++cnt % 30 == 0)
            fprintf(stderr, "[glcmp] f%u mean channel diff %.3f, pixels off by >24: %.2f%%\n", pc_frame, sum / (3.0 * n), 100.0 * big / n);
        if (pc_env->gldump && !dumped && pc_frame >= (unsigned)atoi(pc_env->gldump)) {
            dumped = 1;
            for (int v = 0; v < 2; v++) {
                const uint32_t *im = v ? frame_buf : tmp;
                pc_write_ppm(v ? "glcmp_sw.ppm" : "glcmp_gl.ppm", im, RW, RH);
            }
        }
        return 1;
    }
    finish_frame();
    return 1;
}
int gl_active(void) {
    if (gl_mode < 0) {
        gl_mode = 0;
        if (!pc_env->swrender && pc_cfg_int("Renderer", 1)) {
            gl_mode = glr_init();
            fprintf(stderr, gl_mode ? "[gx] GPU renderer\n" : "[gx] GPU renderer unavailable, software rasterizer\n");
        }
    }
    return gl_mode;
}

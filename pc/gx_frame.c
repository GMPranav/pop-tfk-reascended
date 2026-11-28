/* One SWAP_BUFFERS: rendering the submitted polygons (including the boss arena's two cameras) and the finished pictures. */
#include "gx_internal.h"

static uint32_t *cut3d;
static int cut3d_ok;
const uint32_t *pc_gx_cut3d(void) {
    return cut3d_ok ? cut3d : 0;
}
static uint32_t *cam3d[2];
static int cam3d_ok[2];
static unsigned cam3d_serial[2];
const uint32_t *pc_gx_cam3d(int cam, unsigned *serial) {
    if (!cam3d_ok[cam & 1])
        return 0;
    if (serial)
        *serial = cam3d_serial[cam & 1];
    return cam3d[cam & 1];
}
void pc_gx_cam3d_reset(void) {
    cam3d_ok[0] = cam3d_ok[1] = 0;
}
void render_polys(void) {
    if (pc_dump_req) {
        pc_dump_req = 0;
        dump_polys();
    }
    {
        static int done;
        const char *e = pc_env->dumpframe;
        if (e && !done && pc_frame >= (unsigned)atoi(e)) {
            done = 1;
            dump_polys();
        }
    } /* headless: dump the polygons at that frame */
    if (pc_env->polylog) {
        static unsigned n;
        if (n++ % 15 == 0)
            fprintf(stderr, "[polys] frame %u npolys %d box tests %u passed %u\n", pc_frame, npolys, box_tests, box_pass);
        box_tests = box_pass = 0;
    }
    static int perf = -1;
    static double acc;
    static int cnt;
    if (perf < 0)
        perf = pc_env->perf != 0;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    render_polys_inner();
    if ((pc_gx_arena || pc_gx_narrow) && pc_gx_cam_ok &&
        fw ==
            W * rs) { /* the arena: every 3D frame is kept by the camera that drew it, straight from the renderer (no capture, no frame timing involved) */
        int cm = pc_gx_cam ? 1 : 0;
        size_t bytes = (size_t)W * rs * H * rs * 4;
        if (!cam3d[cm])
            cam3d[cm] = (uint32_t *)malloc(bytes);
        if (cam3d[cm]) {
            pthread_mutex_lock(&fb_mtx);
            memcpy(cam3d[cm], front_buf, bytes);
            cam3d_ok[cm] = 1;
            cam3d_serial[cm]++;
            pthread_mutex_unlock(&fb_mtx);
        }

        { /* the cutscene after the fight: one camera of the rig stays where it was, the other one moves. Of the two alternating streams of frames, the one whose view height changes more is the cutscene's. */
            static float ring[2][6];
            static int cnt[2];
            static unsigned rser;
            unsigned par = rser++ & 1;
            ring[par][cnt[par]++ % 6] = pc_gx_mean_vy;
            float var[2] = {0, 0};
            int ok = cnt[0] >= 4 && cnt[1] >= 4;
            for (int q = 0; q < 2 && ok; q++) {
                float m = 0;
                for (int i = 0; i < 4; i++)
                    m += ring[q][(cnt[q] - 1 - i + 600) % 6];
                m /= 4;
                for (int i = 0; i < 4; i++) {
                    float d = ring[q][(cnt[q] - 1 - i + 600) % 6] - m;
                    var[q] += d * d;
                }
            }
            int cutpar = !ok ? (int)par
                             : (var[0] + var[1] < 0.02f ? (ring[0][(cnt[0] - 1 + 600) % 6] > ring[1][(cnt[1] - 1 + 600) % 6] ? 0 : 1)
                                                        : (var[0] > var[1] ? 0 : 1));
            if ((int)par == cutpar) {
                if (!cut3d)
                    cut3d = (uint32_t *)malloc(bytes);
                if (cut3d) {
                    pthread_mutex_lock(&fb_mtx);
                    memcpy(cut3d, front_buf, bytes);
                    cut3d_ok = 1;
                    pthread_mutex_unlock(&fb_mtx);
                }
            }
        }
    }
    {
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double d = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        pc_perf_poly_ms += d;
        if (d > pc_perf_poly_max)
            pc_perf_poly_max = d;
        pc_perf_poly_n++;
    }
    if (perf) {
        clock_gettime(CLOCK_MONOTONIC, &t1);
        acc += (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        if (++cnt == 60) {
            fprintf(stderr, "[perf] 3D render %.2f ms avg over 60 swaps (scale %d, %d polys)\n", acc / cnt, rs, npolys);
            acc = 0;
            cnt = 0;
        }
    }
}
void render_polys_inner(void) {
    gx_setup();
    fw = (wide_now() ? WIDE_W : W) * rs;
    static uint32_t from = 0xffffffffu;
    static int dumped;
    if (from == 0xffffffffu)
        from = pc_env->gxdump ? (uint32_t)atoi(pc_env->gxdump)
                              : 0xfffffffeu; /* PC_GXDUMP=frame: list the polygons of the first frame at/after it */
    if (pc_frame >= from && !dumped) {
        dumped = 1;
        for (int k = 0; k < npolys; k++) {
            const Poly *p = &polys[k];
            float x0 = 999, x1 = -999, y0 = 999, y1 = -999;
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
            fprintf(stderr, "[gxpoly] %d n=%d attr=%08x tex=%08x (fmt %u %dx%d) pltt=%x bbox %.0f,%.0f-%.0f,%.0f\n", k, p->n, p->attr,
                    p->tex, (p->tex >> 26) & 7, 8 << ((p->tex >> 20) & 7), 8 << ((p->tex >> 23) & 7), p->pltt, x0, y0, x1, y1);
        }
    }
    if (pc_env->gxstat) { /* PC_GXSTAT=1: which 3D features the game uses (summed over 60 swaps) */
        static unsigned n, mode[4], wire, trans, opaque, fogp, texgen[4], lit, depeq, dep_t, back, tex, fmt[8], one_dot, polys_all;
        for (int k = 0; k < npolys; k++) {
            const Poly *p = &polys[k];
            unsigned pa = (p->attr >> 16) & 31;
            mode[(p->attr >> 4) & 3]++;
            polys_all++;
            if (pa == 0)
                wire++;
            else if (pa < 31)
                trans++;
            else
                opaque++;
            if (p->attr & 0x8000)
                fogp++;
            if (p->attr & 15)
                lit++;
            if (p->attr & 0x4000)
                depeq++;
            if (p->attr & 0x800)
                dep_t++;
            if (p->attr & 0x2000)
                one_dot++;
            if (!(p->attr & 0x40))
                back++;
            if ((p->tex >> 26) & 7) {
                tex++;
                texgen[(p->tex >> 30) & 3]++;
                fmt[(p->tex >> 26) & 7]++;
            }
        }
        if (++n % 60 == 0) {
            fprintf(stderr,
                    "[gxstat] f%u DISP3DCNT=%08x (tex %d shade %d alphatest %d blend %d aa %d edge %d fog %d fogmode %d fogshift %d) "
                    "FOG_COLOR=%08x FOG_OFFSET=%04x EDGE0=%08x CLEAR=%08x/%08x ALPHA_TEST=%x TOON0=%04x\n",
                    pc_frame, pc_io_reg32(0x04000060), (int)(pc_io_reg32(0x04000060) & 1), (int)((pc_io_reg32(0x04000060) >> 1) & 1),
                    (int)((pc_io_reg32(0x04000060) >> 2) & 1), (int)((pc_io_reg32(0x04000060) >> 3) & 1),
                    (int)((pc_io_reg32(0x04000060) >> 4) & 1), (int)((pc_io_reg32(0x04000060) >> 5) & 1),
                    (int)((pc_io_reg32(0x04000060) >> 6) & 1), (int)((pc_io_reg32(0x04000060) >> 7) & 1),
                    (int)((pc_io_reg32(0x04000060) >> 8) & 15), pc_io_reg32(0x04000358), pc_io_reg32(0x0400035c) & 0xffff,
                    pc_io_reg32(0x04000330), pc_io_reg32(0x04000350), pc_io_reg32(0x04000354), pc_io_reg32(0x04000340),
                    pc_io_reg32(0x04000380) & 0xffff);
            fprintf(stderr,
                    "[gxstat]  polys/60 swaps %u: modulate %u decal %u toon/highlight %u shadow %u | wire(alpha0) %u translucent %u opaque "
                    "%u | fog-flag %u lit %u depth-equal %u depth-trans %u 1dot %u backface-drawn %u | textured %u (texgen none %u tex %u "
                    "normal %u vertex %u) fmts %u %u %u %u %u %u %u\n",
                    polys_all, mode[0], mode[1], mode[2], mode[3], wire, trans, opaque, fogp, lit, depeq, dep_t, one_dot, back, tex,
                    texgen[0], texgen[1], texgen[2], texgen[3], fmt[1], fmt[2], fmt[3], fmt[4], fmt[5], fmt[6], fmt[7]);
            memset(mode, 0, sizeof mode);
            memset(texgen, 0, sizeof texgen);
            memset(fmt, 0, sizeof fmt);
            wire = trans = opaque = fogp = lit = depeq = dep_t = back = tex = one_dot = polys_all = 0;
        }
    }
    uint32_t cc = pc_io_reg32(0x04000350), cd = pc_io_reg32(0x04000354);
    uint32_t ca = (cc >> 16) & 31;
    uint32_t col =
        ((((cc & 31) * 255 / 31) << 16) | ((((cc >> 5) & 31) * 255 / 31) << 8) | (((cc >> 10) & 31) * 255 / 31)) | ((ca * 255 / 31) << 24);
    float cz = (cd & 0x7fff) / 32767.0f * 2 - 1;
    g_dcnt = pc_io_reg32(0x04000060);
    g_atref = pc_io_reg32(0x04000340) & 31;
    for (int i = 0; i < 32; i++)
        g_toon[i] = (pc_io_reg32(0x04000380 + i / 2 * 4) >> ((i & 1) * 16)) & 0x7fff;
    struct timespec q0, q1;
    clock_gettime(CLOCK_MONOTONIC, &q0);
    for (int k = 0; k < npolys; k++)
        polys[k].hd = (polys[k].tex >> 26) & 7 ? hd_for(polys[k].tex, polys[k].pltt) : 0;
    flicker_log();
    camera_log();
    {
        double vs = 0;
        int vc = 0;
        for (int k = 0; k < npolys; k++)
            for (int i = 0; i < polys[k].n; i++) {
                vs += polys[k].vy[i];
                vc++;
            } /* the arena's upper camera (mean view-space height far below the other one's): seen at least every few frames while the fight runs */
        pc_gx_mean_vy = vc ? (float)(vs / vc) : 0;
        if (vc && vs / vc < -5.0)
            pc_gx_topcam_frame = pc_frame;
        { /* the arena's two cameras are one rig: the same scenery seen from two heights 13.53 view units apart. The cutscene after the fight keeps one of them still and moves the other, so the scenery of the
             two frames stops lining up; that is how the end of the fight is told. */
            struct Cl {
                uint32_t tex, pl;
                int n;
                double x, y, z;
            };
            static struct Cl tab[2][16];
            static int ntab[2];
            static unsigned tab_f[2];
            struct Cl cur_[16];
            int nc = 0;
            static struct Cl all[128];
            int na = 0;
            for (int k = 0; k < npolys; k++) {
                int q = 0;
                for (; q < na; q++)
                    if (all[q].tex == polys[k].tex && all[q].pl == polys[k].pltt)
                        break;
                if (q == na) {
                    if (na == 128)
                        continue;
                    all[na].tex = polys[k].tex;
                    all[na].pl = polys[k].pltt;
                    all[na].n = 0;
                    all[na].x = all[na].y = all[na].z = 0;
                    na++;
                }
                for (int i = 0; i < polys[k].n; i++) {
                    all[q].x += polys[k].vx[i];
                    all[q].y += polys[k].vy[i];
                    all[q].z += polys[k].vz[i];
                    all[q].n++;
                }
            }
            for (int pick = 0; pick < 16; pick++) {
                int bq = -1;
                for (int q = 0; q < na; q++)
                    if (all[q].n >= 12 && (bq < 0 || all[q].n > all[bq].n))
                        bq = q;
                if (bq < 0)
                    break;
                cur_[nc] = all[bq];
                cur_[nc].x /= cur_[nc].n;
                cur_[nc].y /= cur_[nc].n;
                cur_[nc].z /= cur_[nc].n;
                nc++;
                all[bq].n = 0;
            }
            int cam = vc && vs / vc < -5.0, oth = !cam, matches = 0;
            pc_gx_cam = cam;
            pc_gx_cam_ok = vc > 0;
            if (pc_frame - tab_f[oth] < 6)
                for (int q = 0; q < nc; q++)
                    for (int r = 0; r < ntab[oth]; r++)
                        if (cur_[q].tex == tab[oth][r].tex && cur_[q].pl == tab[oth][r].pl &&
                            abs(cur_[q].n - tab[oth][r].n) <= cur_[q].n / 8 + 2) {
                            double dy = cur_[q].y - tab[oth][r].y, want = cam ? -13.53 : 13.53;
                            if (fabs(dy - want) < 0.8 && fabs(cur_[q].x - tab[oth][r].x) < 0.5 && fabs(cur_[q].z - tab[oth][r].z) < 0.5)
                                matches++;
                            break;
                        }
            pc_gx_rig_matches = (unsigned)matches;
            if (matches >= 2)
                pc_gx_rig_frame = pc_frame;
            memcpy(tab[cam], cur_, sizeof cur_);
            ntab[cam] = nc;
            tab_f[cam] = pc_frame;
        }
        pc_gx_npolys = (unsigned)npolys;
        {
            uint32_t best = 0;
            int bn = 0;
            static struct {
                uint32_t t;
                int n;
            } tc[64];
            int nt = 0; /* the texture with the most polygons: a signature of the scene */
            for (int k = 0; k < npolys; k++) {
                int q = 0;
                for (; q < nt; q++)
                    if (tc[q].t == polys[k].tex)
                        break;
                if (q == nt) {
                    if (nt == 64)
                        continue;
                    tc[nt].t = polys[k].tex;
                    tc[nt].n = 0;
                    nt++;
                }
                tc[q].n++;
                if (tc[q].n > bn && polys[k].tex) {
                    bn = tc[q].n;
                    best = polys[k].tex;
                }
            }
            pc_gx_toptex = best;
        }
    }
    if (pc_gx_narrow) { /* boss arena: the upper half is drawn by a camera moved up by 13.53 view units, so the two halves show parallax against each other at the seam.
                                                                          Its vertices are put back to the lower camera's position and the picture is shifted up by ArenaSeam percent of two screens (camera_trace.txt: the cameras differ by exactly that translation) */
        static int pct = -1;
        if (pct < 0)
            pct = pc_cfg_int("ArenaSeam", 100);
        double sum = 0;
        int cnt = 0;
        for (int k = 0; k < npolys; k++)
            for (int i = 0; i < polys[k].n; i++) {
                sum += polys[k].vy[i];
                cnt++;
            }
        if (pct > 0 && cnt && sum / cnt < -5.0) {
            const float T = 13.53f, S = 2.0f * pct / 100.0f, m5 = frame_proj.m[5];
            for (int k = 0; k < npolys; k++)
                for (int i = 0; i < polys[k].n; i++) {
                    Poly *q = &polys[k];
                    float w = 1.0f / q->iw[i];
                    if (w < 1e-3f)
                        continue;
                    float ndc = m5 * (q->vy[i] + T) / w - S;
                    q->y[i] = (1.0f - ndc) * (H / 2.0f);
                }
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &q1);
    if (pc_env->perf) {
        static double ra;
        static int rc;
        ra += (q1.tv_sec - q0.tv_sec) * 1000.0 + (q1.tv_nsec - q0.tv_nsec) / 1e6;
        if (++rc == 60) {
            fprintf(stderr, "[perf] texture lookup %.2f ms\n", ra / rc);
            ra = 0;
            rc = 0;
        }
    }
    if (pc_gx_arena ||
        pc_gx_narrow) { /* the arena's frames are two different cameras one after the other: no in-between frames, and what is shown is the frame just drawn (the camera labels of the pictures rely on it) */
        pthread_mutex_lock(&fb_mtx);
        pq_n = 0;
        pthread_mutex_unlock(&fb_mtx);
        have_prev = 0;
        last_swap_frame = pc_frame;
        if (!(gl_active() && render_gl(col, cz)))
            render_bands(col, cz);
        return;
    }
    if (gl_active() && interp_on()) {
        unsigned gap = pc_frame - last_swap_frame, swap_tick = pc_frame;
        last_swap_frame = pc_frame;
        if (!prev_polys) {
            prev_polys = (Poly *)malloc(sizeof(Poly) * MAX_POLYS);
            cur_copy = (Poly *)malloc(sizeof(Poly) * MAX_POLYS);
            for (int q = 0; q < POOL; q++)
                pool_front[q] = (uint32_t *)calloc((size_t)WIDE_W * rs * RH, 4);
        }
        int done = 0, fin_ok = 0, sF = pool_next, sM = (pool_next + 1) % POOL;
        if (have_prev && gap >= 2 && gap <= 8 && prev_n > 0 && npolys > 0 && prev_polys &&
            (fin_slot = sF, fin_target = 1, fin_ok = render_gl(col, cz), fin_target = 0, fin_ok)) {
            int n = npolys;
            memcpy(cur_copy, polys, sizeof(Poly) * n);
            interp_polys(polys, prev_polys, prev_n, n, pc_env->interp_t ? (float)atof(pc_env->interp_t) : 0.5f);
            fin_slot = sM;
            fin_target = 1;
            gl_reuse_normals = 1;
            render_gl(col, cz);
            gl_reuse_normals = 0;
            fin_target = 0; /* the frame halfway */
            if (pc_env->dump_mf) {
                static unsigned cnt_;
                if (++cnt_ == (unsigned)atoi(pc_env->dump_mf)) {
                    for (int v = 0; v < 2; v++) {
                        pc_write_ppm(v ? "mf_f.ppm" : "mf_m.ppm", pool_front[v ? sF : sM], RW, RH);
                    }
                }
            }
            if (pc_env->trace_mf) {
                static unsigned cnt;
                static double acc;
                size_t px = (size_t)RW * RH;
                double d = 0;
                for (size_t i = 0; i < px; i += 5) {
                    uint32_t a = pool_front[sM][i], b = pool_front[sF][i];
                    d += abs((int)((a >> 16) & 255) - (int)((b >> 16) & 255)) + abs((int)((a >> 8) & 255) - (int)((b >> 8) & 255)) +
                         abs((int)(a & 255) - (int)(b & 255));
                }
                acc += d / (px / 5 * 3.0);
                if (++cnt % 30 == 0) {
                    fprintf(stderr, "[mf] mean difference between the halfway and the new render: %.3f\n", acc / 30);
                    acc = 0;
                }
            }
            memcpy(polys, cur_copy, sizeof(Poly) * n);
            npolys = n;
            done = 1;
            pool_next = (pool_next + 2) % POOL;
            pthread_mutex_lock(&fb_mtx);
            if (pq_n > 4)
                pq_n = 0;
            pq[pq_n].tick = swap_tick + 2;
            pq[pq_n++].slot = sM;
            pq[pq_n].tick = swap_tick + 3;
            pq[pq_n++].slot = sF;
            pthread_mutex_unlock(&fb_mtx);
        }
        {
            static unsigned nd, nn;
            if (done)
                nd++;
            else
                nn++;
            if (pc_env->trace_swap && (nd + nn) % 120 == 0)
                fprintf(stderr, "[interp] %u interpolated, %u not (gap %u, polys %d / prev %d, matched per frame %u)\n", nd, nn, gap,
                        npolys, prev_n, g_matched / (nd ? nd : 1));
        }
        if (!done) {
            pthread_mutex_lock(&fb_mtx);
            pq_n = 0;
            pthread_mutex_unlock(&fb_mtx);
            if (!render_gl(col, cz))
                render_bands(col, cz);
        }
        if (prev_polys && npolys <= MAX_POLYS) {
            memcpy(prev_polys, polys, sizeof(Poly) * npolys);
            prev_n = npolys;
            have_prev = 1;
        }
        return;
    }
    if (!(gl_active() && render_gl(col, cz)))
        render_bands(col, cz);
}

const uint32_t *pc_gx_frame(void) {
    gx_setup();
    return rs == 1 ? front_buf : low_buf;
}
int pc_gx_scale(void) {
    gx_setup();
    return rs;
}
int pc_gx_width(void) {
    gx_setup();
    return fw;
}
const uint32_t *pc_gx_frame_hd(int *scale) {
    gx_setup();
    *scale = rs;
    return front_buf;
}

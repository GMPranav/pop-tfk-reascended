/* DS 3D engine: the geometry engine and the command FIFO.
   The game feeds commands either through the packed command FIFO (0x04000400, four command bytes then their parameters) or through
   the individual command ports (0x04000440 + 4 * (cmd - 0x10)). Commands maintain the four matrix stacks, transform and light vertices
   and assemble polygons; SWAP_BUFFERS rasterizes everything submitted since the last swap into a 256x192 RGBA image that gfx2d.c
   composites as the BG0 3D layer. Matrices are float, row-vector convention like the hardware (v' = v * M, MTX_MULT: C = P * C).
   Not implemented: edge marking, fog, anti-aliasing, specular lighting, wireframe polygons, normal texgen, clear-colour bitmap. */
#include "gx_internal.h"

RotEntry rot_tab[128];
int n_rot;      /* model-view rotations seen this frame and how many polygons used each */
Mat frame_proj; /* projection in force when the first polygon of the frame was emitted */
Mat proj;       /* current projection matrix */
static Mat pos, vec, texm, pos_stack[32], vec_stack[32], proj_stack, tex_stack;
static int mode, sp; /* matrix mode, position stack pointer */
static float vtx_x, vtx_y, vtx_z, cur_r = 31, cur_g = 31, cur_b = 31, cur_s, cur_t;
static uint32_t attr_pending, attr, texparam, pltt_base, dif_amb, spe_emi;
static float light_dir[4][3], light_col[4][3];
static int vp_x1, vp_y1, vp_x2 = 255, vp_y2 = 191;
static int prim = -1; /* BEGIN_VTXS type, -1 outside */
static Vtx pv[4];     /* vertices of the primitive being assembled */
static int pn, strip_n;
static Vtx strip_prev[2];
Poly polys[MAX_POLYS];
int npolys;
int rs = 1, hd_color; /* render scale (internal resolution = 256*rs x 192*rs), 8-bit colour path */
int fw;               /* width of the current render target in pixels: 256 * rs, or WIDE_W * rs for the widescreen 3D scene */
int wide_cfg;
int pc_persp_patched; /* the game's last perspective call was widened to 16:9 (widescreen.c) */
uint32_t *frame_buf, *front_buf, low_buf[W * H];
/* Render interpolation: the game steps its logic every 2nd VBlank (30 a second). Every swap is rendered twice: the new frame and a frame halfway between the previous and the new one.
   Both go into held buffers and are shown on a fixed schedule by pc_gx_tick (once per VBlank, on the clock thread): the halfway frame two VBlanks after the VBlank the swap started in,
   the new frame one VBlank after that. The swap (two renders, 10 to 20 ms) always finishes well before its slot, so the 60 Hz cadence never repeats or skips a picture. */
uint32_t *pool_front[POOL], pool_low[POOL][W * H];
int pool_next, fin_slot;
PresentSlot pq[8];
int pq_n;
pthread_mutex_t fb_mtx = PTHREAD_MUTEX_INITIALIZER;
Poly *prev_polys, *cur_copy;
int prev_n, have_prev;
unsigned last_swap_frame;
float *depth_buf;
void gx_setup(void) {
    if (frame_buf)
        return;
    rs = pc_cfg_int("Render3D", 2);
    if (pc_env->render3d)
        rs = atoi(pc_env->render3d);
    if (rs < 1)
        rs = 1;
    if (rs > 4)
        rs = 4;
    int hd = pc_cfg_int("RemasterTextures", 1) && !pc_env->nohdtex && pc_texhd_init(pc_game_dir);
    hd_color = rs > 1 || hd || pc_env->hdcolor;
    wide_cfg = pc_screen_mode() == 2;
    fw = W * rs;
    frame_buf = (uint32_t *)calloc((size_t)WIDE_W * rs * RH, 4);
    front_buf = (uint32_t *)calloc((size_t)WIDE_W * rs * RH, 4);
    depth_buf = (float *)calloc((size_t)WIDE_W * rs * RH, 4);
}
static float pos_result[4], vec_result[3];
static int box_result = 1;
unsigned box_tests, box_pass;

/* parameter counts for the packed FIFO; -1 = unknown command (treated as no parameters) */
static int nparams(int c) {
    switch (c) {
        case 0x10:
        case 0x12:
        case 0x13:
        case 0x14: return 1;
        case 0x16: return 16;
        case 0x17: return 12;
        case 0x18: return 16;
        case 0x19: return 12;
        case 0x1a: return 9;
        case 0x1b:
        case 0x1c: return 3;
        case 0x20:
        case 0x21:
        case 0x22:
        case 0x24:
        case 0x25:
        case 0x26:
        case 0x27:
        case 0x28:
        case 0x29:
        case 0x2a:
        case 0x2b: return 1;
        case 0x23: return 2;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33: return 1;
        case 0x34: return 32;
        case 0x40:
        case 0x50:
        case 0x60: return 1;
        case 0x70: return 3;
        case 0x71: return 2;
        case 0x72: return 1;
        default: return 0;
    }
}

static void ident(Mat *m) {
    memset(m, 0, sizeof *m);
    m->m[0] = m->m[5] = m->m[10] = m->m[15] = 1;
}
static Mat mul(const Mat *a, const Mat *b) { /* (a * b)[r][c] = sum a[r][k] * b[k][c] */
    Mat o;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            float s = 0;
            for (int k = 0; k < 4; k++)
                s += a->m[r * 4 + k] * b->m[k * 4 + c];
            o.m[r * 4 + c] = s;
        }
    return o;
}
static Mat *cur(int which) {
    return which == 0 ? &proj : which == 1 ? &pos : which == 2 ? &pos : &texm;
}
static float fx(uint32_t v) {
    return (float)(int32_t)v / 4096.0f;
}
static int s10(uint32_t v) {
    return (int)(v << 22) >> 22;
}

static void apply(const Mat *p) { /* current = param * current, for the current matrix mode */
    Mat *c = cur(mode);
    *c = mul(p, c);
    if (mode == 2)
        vec = mul(p, &vec);
}

static void mtx_load(const uint32_t *p, int n) {
    Mat m;
    ident(&m);
    if (n == 16)
        for (int i = 0; i < 16; i++)
            m.m[i] = fx(p[i]);
    else
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c++)
                m.m[r * 4 + c] = fx(p[r * 3 + c]);
    *cur(mode) = m;
    if (mode == 2)
        vec = m;
}
static void mtx_mult(const uint32_t *p, int n) {
    Mat m;
    ident(&m);
    if (n == 16)
        for (int i = 0; i < 16; i++)
            m.m[i] = fx(p[i]);
    else if (n == 12)
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c++)
                m.m[r * 4 + c] = fx(p[r * 3 + c]);
    else
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                m.m[r * 4 + c] = fx(p[r * 3 + c]);
    apply(&m);
}

/* lighting: returns colour 0..31 */
static void light_vertex(float nx, float ny, float nz, float *or_, float *og, float *ob) {
    float dr = (float)(dif_amb & 31), dg = (float)((dif_amb >> 5) & 31), db = (float)((dif_amb >> 10) & 31);
    float ar = (float)((dif_amb >> 16) & 31), ag = (float)((dif_amb >> 21) & 31), ab = (float)((dif_amb >> 26) & 31);
    float er = (float)(spe_emi >> 16 & 31), eg = (float)((spe_emi >> 21) & 31), eb = (float)((spe_emi >> 26) & 31);
    float r = er, g = eg, b = eb;
    for (int i = 0; i < 4; i++) {
        if (!(attr & (1u << i)))
            continue;
        float d = -(nx * light_dir[i][0] + ny * light_dir[i][1] + nz * light_dir[i][2]);
        if (d < 0)
            d = 0;
        if (d > 1)
            d = 1;
        r += (light_col[i][0] / 31) * (dr * d + ar);
        g += (light_col[i][1] / 31) * (dg * d + ag);
        b += (light_col[i][2] / 31) * (db * d + ab);
    }
    *or_ = r > 31 ? 31 : r;
    *og = g > 31 ? 31 : g;
    *ob = b > 31 ? 31 : b;
}

static void emit_poly(const Vtx *in, int n);

static Vtx make_vertex(void) {
    Mat clip = mul(&pos, &proj);
    Vtx v;
    float x = vtx_x, y = vtx_y, z = vtx_z;
    v.cx = x * clip.m[0] + y * clip.m[4] + z * clip.m[8] + clip.m[12];
    v.cy = x * clip.m[1] + y * clip.m[5] + z * clip.m[9] + clip.m[13];
    v.cz = x * clip.m[2] + y * clip.m[6] + z * clip.m[10] + clip.m[14];
    v.cw = x * clip.m[3] + y * clip.m[7] + z * clip.m[11] + clip.m[15];
    v.r = cur_r;
    v.g = cur_g;
    v.b = cur_b;
    v.vx = x * pos.m[0] + y * pos.m[4] + z * pos.m[8] + pos.m[12];
    v.vy = x * pos.m[1] + y * pos.m[5] + z * pos.m[9] + pos.m[13];
    v.vz = x * pos.m[2] + y * pos.m[6] + z * pos.m[10] + pos.m[14];
    uint32_t gen = (texparam >> 30) & 3;
    if (gen == 1) { /* texcoord transformed by the texture matrix */
        if (pc_env->trace_texm) {
            static unsigned lastf = ~0u, shown;
            if (pc_frame != lastf && shown < 400) {
                lastf = pc_frame;
                shown++;
                fprintf(stderr, "[texm] f%u fmt %u size %ux%u m0 %.4f m4 %.4f m8 %.4f m12 %.4f | m1 %.4f m5 %.4f m9 %.4f m13 %.4f\n",
                        pc_frame, (texparam >> 26) & 7, 8 << ((texparam >> 20) & 7), 8 << ((texparam >> 23) & 7), texm.m[0], texm.m[4],
                        texm.m[8], texm.m[12], texm.m[1], texm.m[5], texm.m[9], texm.m[13]);
            }
        }
        v.s =
            cur_s * texm.m[0] + cur_t * texm.m[4] + texm.m[8] +
            texm.m
                [12]; /* the translation is in 1/16 texel: a 64 texel wide texture wraps at 1024 (measured on the sand streaks); it was applied 16x too fast */
        v.t = cur_s * texm.m[1] + cur_t * texm.m[5] + texm.m[9] + texm.m[13];
    } else {
        v.s = cur_s;
        v.t = cur_t;
    }
    return v;
}

static void submit_vertex(void) {
    if (prim < 0)
        return;
    Vtx v = make_vertex();
    switch (prim) {
        case 0:
            pv[pn++] = v;
            if (pn == 3) {
                emit_poly(pv, 3);
                pn = 0;
            }
            break;
        case 1:
            pv[pn++] = v;
            if (pn == 4) {
                emit_poly(pv, 4);
                pn = 0;
            }
            break;
        case 2: /* triangle strip */
            if (strip_n < 2) {
                strip_prev[strip_n++] = v;
                break;
            }
            {
                Vtx t[3];
                if (strip_n & 1) {
                    t[0] = strip_prev[1];
                    t[1] = strip_prev[0];
                } else {
                    t[0] = strip_prev[0];
                    t[1] = strip_prev[1];
                }
                t[2] = v;
                emit_poly(t, 3);
                strip_prev[0] = strip_prev[1];
                strip_prev[1] = v;
                strip_n++;
                if (strip_n > 1000000)
                    strip_n = 2;
            }
            break;
        case 3: /* quad strip: (v0 v1 v3 v2) per pair */
            pv[pn++] = v;
            if (pn == 2 && strip_n == 0) {
                strip_prev[0] = pv[0];
                strip_prev[1] = pv[1];
                pn = 0;
                strip_n = 1;
            } else if (pn == 2 && strip_n) {
                Vtx q[4] = {strip_prev[0], strip_prev[1], pv[1], pv[0]};
                emit_poly(q, 4);
                strip_prev[0] = pv[0];
                strip_prev[1] = pv[1];
                pn = 0;
            }
            break;
    }
}

/* ---- clipping and polygon setup ---- */
static Vtx lerp(const Vtx *a, const Vtx *b, float t) {
    Vtx o;
    const float *pa = &a->cx, *pb = &b->cx;
    float *po = &o.cx;
    for (int i = 0; i < 12; i++)
        po[i] = pa[i] + (pb[i] - pa[i]) * t;
    return o;
}
static int clip_plane(const Vtx *in, int n, Vtx *out, int far) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const Vtx *a = &in[i], *b = &in[(i + 1) % n];
        float da = far ? a->cw - a->cz : a->cz + a->cw, db = far ? b->cw - b->cz : b->cz + b->cw;
        if (da >= 0)
            out[m++] = *a;
        if ((da >= 0) != (db >= 0))
            out[m++] = lerp(a, b, da / (da - db));
        if (m > MAX_VERTS - 2)
            break;
    }
    return m;
}

/* widescreen: while the 3D engine drives the main screen (levels, the map) the scene is rendered 16:9: same pixel scale, more of the world at the sides */
volatile unsigned pc_gx_npolys, pc_gx_toptex, pc_gx_rig_frame, pc_gx_rig_matches;
volatile int pc_gx_cam, pc_gx_cam_ok; /* which of the arena's two cameras (1 = the upper one) drew the latest 3D frame */
volatile unsigned pc_gx_topcam_frame;
volatile float pc_gx_mean_vy; /* the last frame with the arena's upper camera, and the mean view-space height of the last 3D frame */
volatile int
    pc_gx_narrow; /* set by the 2D compositor while the scenes swap screens every frame (boss arena): the 3D frame stays 4:3 then */
volatile int
    pc_gx_arena; /* the game's dual screen routine is on (the boss arena and the cutscenes of its fight): the 3D frame stays 4:3 then
*/
int wide_now(void) {
    return wide_cfg && !pc_gx_narrow && !pc_gx_arena && (pc_io_reg32(0x04000000) & 8);
}

static void emit_poly(const Vtx *in, int n) {
    if (npolys >= MAX_POLYS)
        return;
    Vtx a[MAX_VERTS], b[MAX_VERTS];
    memcpy(a, in, n * sizeof(Vtx));
    n = clip_plane(a, n, b, 0);
    if (n < 3)
        return;
    n = clip_plane(b, n, a, 1);
    if (n < 3)
        return;
    if (npolys == 0) {
        frame_proj = proj;
        n_rot = 0;
    }
    {
        float k[9] = {pos.m[0], pos.m[1], pos.m[2], pos.m[4], pos.m[5], pos.m[6], pos.m[8], pos.m[9], pos.m[10]};
        int f = -1;
        float tk[3] = {pos.m[12], pos.m[13], pos.m[14]}; /* camera translation too: props that share the rotation have their own */
        for (int q = 0; q < n_rot && f < 0; q++) {
            int same = 1;
            for (int j = 0; j < 9; j++)
                if (fabsf(rot_tab[q].r[j] - k[j]) > 2e-3f) {
                    same = 0;
                    break;
                }
            for (int j = 0; j < 3 && same; j++)
                if (fabsf(rot_tab[q].t[j] - tk[j]) > 0.05f)
                    same = 0;
            if (same)
                f = q;
        }
        if (f < 0 && n_rot < 128) {
            f = n_rot++;
            memcpy(rot_tab[f].r, k, sizeof k);
            memcpy(rot_tab[f].t, tk, sizeof tk);
            rot_tab[f].n = 0;
        }
        if (f >= 0)
            rot_tab[f].n++;
    }
    if (pc_env->trace_proj) {
        static float lastm0, lastm5;
        static unsigned cnt;
        if (proj.m[0] != lastm0 || proj.m[5] != lastm5) {
            lastm0 = proj.m[0];
            lastm5 = proj.m[5];
            if (cnt++ < 400)
                fprintf(stderr, "[proj] f%u poly %d m0 %.4f m5 %.4f m10 %.4f m14 %.4f m11 %.1f m15 %.1f\n", pc_frame, npolys, proj.m[0],
                        proj.m[5], proj.m[10], proj.m[14], proj.m[11], proj.m[15]);
        }
    }
    Poly *p = &polys[npolys];
    p->n = n;
    p->attr = attr;
    p->tex = texparam;
    p->pltt = pltt_base;
    if (pc_env->trace_red) {
        float r = 0, g = 0, b = 0;
        for (int i = 0; i < n; i++) {
            r += a[i].r;
            g += a[i].g;
            b += a[i].b;
        }
        r /= n;
        g /= n;
        b /= n;
        if (r > 14 && g < r * 0.45f && b < r * 0.45f) {
            static unsigned cnt;
            if (cnt++ % 40 == 0 && cnt < 4000)
                fprintf(stderr,
                        "[red] f%u tex %08x pltt %x attr %08x rgb %.0f %.0f %.0f dif %08x spe %08x lights %d "
                        "(%.0f,%.0f,%.0f)(%.0f,%.0f,%.0f)(%.0f,%.0f,%.0f)(%.0f,%.0f,%.0f)\n",
                        pc_frame, texparam, pltt_base, attr, r, g, b, dif_amb, spe_emi, attr & 15, light_col[0][0], light_col[0][1],
                        light_col[0][2], light_col[1][0], light_col[1][1], light_col[1][2], light_col[2][0], light_col[2][1],
                        light_col[2][2], light_col[3][0], light_col[3][1], light_col[3][2]);
        }
    }
    float vw = (float)(vp_x2 - vp_x1 + 1), vh = (float)(vp_y2 - vp_y1 + 1), area = 0, xoff = 0.0f, kx = 1.0f;
    if (wide_now()) {
        if (pc_persp_patched)
            kx = (float)WIDE_W / W;
        else
            xoff = (float)((WIDE_W - W) / 2);
    } /* patched projection: the viewport simply gets wider; otherwise the 4:3 picture is centred */
    for (int i = 0; i < n; i++) {
        float w = a[i].cw < 1e-6f ? 1e-6f : a[i].cw;
        p->x[i] = (vp_x1 + (a[i].cx / w + 1) * 0.5f * vw) * kx + xoff;
        p->y[i] = 191 - (vp_y1 + (a[i].cy / w + 1) * 0.5f * vh);
        p->z[i] = a[i].cz / w;
        p->iw[i] = 1 / w;
        p->r[i] = a[i].r;
        p->g[i] = a[i].g;
        p->b[i] = a[i].b;
        p->s[i] = a[i].s;
        p->t[i] = a[i].t;
        p->vx[i] = a[i].vx;
        p->vy[i] = a[i].vy;
        p->vz[i] = a[i].vz;
    }
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        area += p->x[i] * p->y[j] - p->x[j] * p->y[i];
    }
    int front = area < 0; /* screen y points down: clockwise on screen = negative */
    if (front ? !(attr & 0x80) : !(attr & 0x40))
        return; /* culled */
    npolys++;
}

int gl_mode = -1;
uint32_t swap_param; /* SWAP_BUFFERS parameter: bit0 manual translucent sorting, bit1 w-buffering */

/* ---- command execution ---- */
void pc_gx_init(void);
static void exec(int c, const uint32_t *p) {
    switch (c) {
        case 0x10: mode = p[0] & 3; break;
        case 0x11:
            if (mode == 0)
                proj_stack = proj;
            else if (mode == 3)
                tex_stack = texm;
            else {
                if (sp < 31) {
                    pos_stack[sp] = pos;
                    vec_stack[sp] = vec;
                }
                sp = (sp + 1) & 63;
            }
            break;
        case 0x12: {
            int n = (int)(p[0] << 26) >> 26;
            if (mode == 0)
                proj = proj_stack;
            else if (mode == 3)
                texm = tex_stack;
            else {
                sp -= n;
                if (sp < 0)
                    sp = 0;
                if (sp > 30)
                    sp = 30;
                pos = pos_stack[sp];
                vec = vec_stack[sp];
            }
            break;
        }
        case 0x13:
            if (mode == 0)
                proj_stack = proj;
            else if (mode == 3)
                tex_stack = texm;
            else {
                int i = p[0] & 31;
                if (i < 31) {
                    pos_stack[i] = pos;
                    vec_stack[i] = vec;
                }
            }
            break;
        case 0x14:
            if (mode == 0)
                proj = proj_stack;
            else if (mode == 3)
                texm = tex_stack;
            else {
                int i = p[0] & 31;
                if (i < 31) {
                    pos = pos_stack[i];
                    vec = vec_stack[i];
                }
            }
            break;
        case 0x15:
            ident(cur(mode));
            if (mode == 2)
                ident(&vec);
            break;
        case 0x16: mtx_load(p, 16); break;
        case 0x17: mtx_load(p, 12); break;
        case 0x18: mtx_mult(p, 16); break;
        case 0x19: mtx_mult(p, 12); break;
        case 0x1a: mtx_mult(p, 9); break;
        case 0x1b: {
            Mat m;
            ident(&m);
            m.m[0] = fx(p[0]);
            m.m[5] = fx(p[1]);
            m.m[10] = fx(p[2]);
            Mat *c2 = cur(mode);
            *c2 = mul(&m, c2);
            break;
        }
        case 0x1c: {
            Mat m;
            ident(&m);
            m.m[12] = fx(p[0]);
            m.m[13] = fx(p[1]);
            m.m[14] = fx(p[2]);
            apply(&m);
            break;
        }
        case 0x20:
            cur_r = (float)(p[0] & 31);
            cur_g = (float)((p[0] >> 5) & 31);
            cur_b = (float)((p[0] >> 10) & 31);
            break;
        case 0x21: {
            float nx = s10(p[0]) / 512.0f, ny = s10(p[0] >> 10) / 512.0f, nz = s10(p[0] >> 20) / 512.0f;
            float tx = nx * vec.m[0] + ny * vec.m[4] + nz * vec.m[8], ty = nx * vec.m[1] + ny * vec.m[5] + nz * vec.m[9],
                  tz = nx * vec.m[2] + ny * vec.m[6] + nz * vec.m[10];
            {
                uint32_t save = attr;
                attr = attr_pending;
                light_vertex(tx, ty, tz, &cur_r, &cur_g, &cur_b);
                attr = save;
            } /* always: with no light enabled the vertex colour is the emission colour, not whatever COLOR / NORMAL left before (a stale red tinted the flag) */
            break;
        }
        case 0x22:
            cur_s = (float)(int16_t)(p[0] & 0xffff);
            cur_t = (float)(int16_t)(p[0] >> 16);
            break;
        case 0x23:
            vtx_x = (int16_t)(p[0] & 0xffff) / 4096.0f;
            vtx_y = (int16_t)(p[0] >> 16) / 4096.0f;
            vtx_z = (int16_t)(p[1] & 0xffff) / 4096.0f;
            submit_vertex();
            break;
        case 0x24:
            vtx_x = s10(p[0]) / 64.0f;
            vtx_y = s10(p[0] >> 10) / 64.0f;
            vtx_z = s10(p[0] >> 20) / 64.0f;
            submit_vertex();
            break;
        case 0x25:
            vtx_x = (int16_t)(p[0] & 0xffff) / 4096.0f;
            vtx_y = (int16_t)(p[0] >> 16) / 4096.0f;
            submit_vertex();
            break;
        case 0x26:
            vtx_x = (int16_t)(p[0] & 0xffff) / 4096.0f;
            vtx_z = (int16_t)(p[0] >> 16) / 4096.0f;
            submit_vertex();
            break;
        case 0x27:
            vtx_y = (int16_t)(p[0] & 0xffff) / 4096.0f;
            vtx_z = (int16_t)(p[0] >> 16) / 4096.0f;
            submit_vertex();
            break;
        case 0x28:
            vtx_x += s10(p[0]) / 4096.0f;
            vtx_y += s10(p[0] >> 10) / 4096.0f;
            vtx_z += s10(p[0] >> 20) / 4096.0f;
            submit_vertex();
            break;
        case 0x29: attr_pending = p[0]; break;
        case 0x2a: texparam = p[0]; break;
        case 0x2b: pltt_base = p[0] & 0x1fff; break;
        case 0x30:
            dif_amb = p[0];
            if (p[0] & 0x8000) {
                cur_r = (float)(p[0] & 31);
                cur_g = (float)((p[0] >> 5) & 31);
                cur_b = (float)((p[0] >> 10) & 31);
            }
            break;
        case 0x31: spe_emi = p[0]; break;
        case 0x32: {
            int i = p[0] >> 30;
            float nx = s10(p[0]) / 512.0f, ny = s10(p[0] >> 10) / 512.0f, nz = s10(p[0] >> 20) / 512.0f;
            light_dir[i][0] = nx * vec.m[0] + ny * vec.m[4] + nz * vec.m[8];
            light_dir[i][1] = nx * vec.m[1] + ny * vec.m[5] + nz * vec.m[9];
            light_dir[i][2] = nx * vec.m[2] + ny * vec.m[6] + nz * vec.m[10];
            break;
        }
        case 0x33: {
            int i = p[0] >> 30;
            light_col[i][0] = (float)(p[0] & 31);
            light_col[i][1] = (float)((p[0] >> 5) & 31);
            light_col[i][2] = (float)((p[0] >> 10) & 31);
            break;
        }
        case 0x40:
            attr = attr_pending;
            prim = p[0] & 3;
            pn = 0;
            strip_n = 0;
            break;
        case 0x41: prim = -1; break;
        case 0x50:
            swap_param = p[0];
            if (pc_env->trace_phase) {
                struct timespec tq;
                clock_gettime(CLOCK_MONOTONIC, &tq);
                static unsigned ph[8], np;
                double d = tq.tv_sec * 1000.0 + tq.tv_nsec / 1e6 - pc_vblank_qpc;
                int b = (int)(d / 3.0);
                if (b > 7)
                    b = 7;
                if (b < 0)
                    b = 0;
                ph[b]++;
                if (++np % 240 == 0) {
                    fprintf(stderr, "[phase] ms since VBlank at swap, 3 ms buckets: %u %u %u %u %u %u %u %u+\n", ph[0], ph[1], ph[2], ph[3],
                            ph[4], ph[5], ph[6], ph[7]);
                    memset(ph, 0, sizeof ph);
                }
            }
            if (pc_env->trace_swap) {
                static unsigned n, f0, last, gh[8];
                if (n == 0)
                    f0 = pc_frame;
                {
                    unsigned g = pc_frame - last;
                    gh[g > 7 ? 7 : g]++;
                    if (g >= 3 && n > 200 && n % 4 == 0)
                        fprintf(stderr, "[slow] f%u gap %u\n", pc_frame, g);
                    if (n % 360 == 359) {
                        fprintf(stderr, "[gaps] 1:%u 2:%u 3:%u 4:%u 5+:%u\n", gh[1], gh[2], gh[3], gh[4], gh[5] + gh[6] + gh[7]);
                        memset(gh, 0, sizeof gh);
                    }
                }
                if (++n % 120 == 0) {
                    fprintf(stderr, "[swap] %u swaps in %u vblanks (last gap %u)\n", 120u, pc_frame - f0, pc_frame - last);
                    f0 = pc_frame;
                }
                last = pc_frame;
            }
            {
                const char *e = pc_env->dumpswapring;
                static int done_;
                if (e && !done_ && pc_frame > (unsigned)atoi(e)) {
                    static int seen;
                    if (++seen == 4) {
                        done_ = 1;
                        FILE *rf = fopen("swapring.txt", "w");
                        if (rf) {
                            for (int k = 6000; k > 0; k--)
                                fprintf(rf, "%08x\n", rt_ring[(rt_ringpos - k) & 65535]);
                            fclose(rf);
                        }
                    }
                }
            }
            render_polys();
            npolys = 0;
            break;
        case 0x60:
            vp_x1 = p[0] & 255;
            vp_y1 = (p[0] >> 8) & 255;
            vp_x2 = (p[0] >> 16) & 255;
            vp_y2 = (p[0] >> 24) & 255;
            break;
        case 0x70: { /* BOX_TEST: conservative frustum test of the 8 corners */
            float x = (int16_t)(p[0] & 0xffff) / 4096.0f, y = (int16_t)(p[0] >> 16) / 4096.0f, z = (int16_t)(p[1] & 0xffff) / 4096.0f;
            float w = (int16_t)(p[1] >> 16) / 4096.0f, h = (int16_t)(p[2] & 0xffff) / 4096.0f, d = (int16_t)(p[2] >> 16) / 4096.0f;
            Mat clip = mul(&pos, &proj);
            int outside[6] = {1, 1, 1, 1, 1, 1};
            for (int k = 0; k < 8; k++) {
                float vx = x + ((k & 1) ? w : 0), vy = y + ((k & 2) ? h : 0), vz = z + ((k & 4) ? d : 0);
                float cx = vx * clip.m[0] + vy * clip.m[4] + vz * clip.m[8] + clip.m[12],
                      cy = vx * clip.m[1] + vy * clip.m[5] + vz * clip.m[9] + clip.m[13];
                float cz = vx * clip.m[2] + vy * clip.m[6] + vz * clip.m[10] + clip.m[14],
                      cw = vx * clip.m[3] + vy * clip.m[7] + vz * clip.m[11] + clip.m[15];
                if (cx >= -cw)
                    outside[0] = 0;
                if (cx <= cw)
                    outside[1] = 0;
                if (cy >= -cw)
                    outside[2] = 0;
                if (cy <= cw)
                    outside[3] = 0;
                if (cz >= -cw)
                    outside[4] = 0;
                if (cz <= cw)
                    outside[5] = 0;
            }
            box_result = !(outside[0] | outside[1] | outside[2] | outside[3] | outside[4] | outside[5]);
            box_tests++;
            box_pass += box_result;
            break;
        }
        case 0x71: {
            vtx_x = (int16_t)(p[0] & 0xffff) / 4096.0f;
            vtx_y = (int16_t)(p[0] >> 16) / 4096.0f;
            vtx_z = (int16_t)(p[1] & 0xffff) / 4096.0f;
            Vtx v = make_vertex();
            pos_result[0] = v.cx;
            pos_result[1] = v.cy;
            pos_result[2] = v.cz;
            pos_result[3] = v.cw;
            if (pc_env->trace_pos && v.cw > 0)
                fprintf(stderr, "[pos] f%u src %.2f %.2f %.2f -> screen %.1f %.1f\n", pc_frame, vtx_x, vtx_y, vtx_z,
                        (v.cx / v.cw + 1) * 128, (1 - v.cy / v.cw) * 96);
            break;
        }
        case 0x72: {
            float nx = s10(p[0]) / 512.0f, ny = s10(p[0] >> 10) / 512.0f, nz = s10(p[0] >> 20) / 512.0f;
            vec_result[0] = nx * vec.m[0] + ny * vec.m[4] + nz * vec.m[8];
            vec_result[1] = nx * vec.m[1] + ny * vec.m[5] + nz * vec.m[9];
            vec_result[2] = nx * vec.m[2] + ny * vec.m[6] + nz * vec.m[10];
            break;
        }
        default: break;
    }
}

static uint32_t pk, pk_n, params[32], np;
static int pend_cmd, pend_left;
static void advance(void) {
    while (pk_n > 0 && pend_left == 0) {
        int c = pk & 0xff;
        pk >>= 8;
        pk_n--;
        int n = nparams(c);
        if (n == 0) {
            if (c)
                exec(c, params);
        } else {
            pend_cmd = c;
            pend_left = n;
            np = 0;
        }
    }
}
static void fifo_word(uint32_t v) {
    if (pend_left > 0) {
        params[np++] = v;
        if (--pend_left == 0)
            exec(pend_cmd, params);
        advance();
        return;
    }
    pk = v;
    pk_n = 4;
    advance();
}

static uint32_t port_params[256][32];
static int port_n[256];
void pc_gx_write(uint32_t addr, uint32_t value) {
    static int inited;
    if (!inited) {
        inited = 1;
        pc_gx_init();
    }
    if (addr < 0x04000440) {
        fifo_word(value);
        return;
    }
    int cmd = (int)((addr - 0x04000400) >> 2);
    if (cmd > 0x72)
        return;
    int n = nparams(cmd);
    if (n == 0) {
        exec(cmd, port_params[cmd]);
        return;
    }
    port_params[cmd][port_n[cmd]++] = value;
    if (port_n[cmd] >= n) {
        port_n[cmd] = 0;
        exec(cmd, port_params[cmd]);
    }
}

uint32_t pc_gx_status(void) {
    return 0x06000000u | (box_result << 1) | ((uint32_t)(sp & 31) << 8);
}

uint32_t pc_gx_read(uint32_t a) {
    if (a >= 0x04000620 && a < 0x04000630)
        return (uint32_t)(int32_t)(pos_result[(a - 0x04000620) >> 2] * 4096.0f);
    if (a >= 0x04000630 && a < 0x04000638) {
        int i = (a - 0x04000630) >> 1;
        return (uint32_t)(int32_t)(vec_result[i] * 4096.0f) & 0xffff;
    }
    if (a >= 0x04000640 && a < 0x04000680) {
        Mat c = mul(&pos, &proj);
        return (uint32_t)(int32_t)(c.m[(a - 0x04000640) >> 2] * 4096.0f);
    }
    if (a >= 0x04000680 && a < 0x040006a4) {
        int i = (a - 0x04000680) >> 2;
        return (uint32_t)(int32_t)(vec.m[(i / 3) * 4 + i % 3] * 4096.0f);
    }
    return 0;
}

void pc_gx_init(void) {
    ident(&proj);
    ident(&pos);
    ident(&vec);
    ident(&texm);
    ident(&proj_stack);
    ident(&tex_stack);
    for (int i = 0; i < 32; i++) {
        ident(&pos_stack[i]);
        ident(&vec_stack[i]);
    }
}

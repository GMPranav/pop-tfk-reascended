/* What the modules of the DS 3D engine share. The rest of the port uses pc.h and pc_gx.h.

     gx.c          geometry engine and command FIFO: matrices, lighting, clipping, the list of polygons of the frame
     gx_frame.c    SWAP_BUFFERS: rendering that list (with the boss arena's two cameras) and handing out the pictures
     gx_interp.c   the halfway frames and the VBlank schedule that shows them
     gx_texture.c  texture memory, HD textures, capture, the GPU texture cache, materials
     gx_raster.c   software rasterizer
     gx_gl.c       GPU renderer: polygons to vertex and batch lists (glr.c draws them)
     gx_light.c    sun, shadow map matrix and normals for the GPU renderer
     gx_fx.c       procedural effects of the GPU renderer
     gx_debug.c    polygon dumps and traces */
#ifndef PC_GX_INTERNAL_H
#define PC_GX_INTERNAL_H
#include "pc.h"
#include "pc_gx.h"
#include "pc_util.h"
#include "texhd.h"
#include "glr.h"
#include "sprite_override.h"
#include <direct.h>
#include "pc_layout.h"
#include "dsp.h"
#include <math.h>
#include <time.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define W 256
#define H 192
#define MAX_POLYS 16384
#define MAX_VERTS 10
#define WIDE_W 342 /* 16:9 at the height of a DS screen (341.3 rounded to an even number) */
#define RW (fw)    /* size of the current render target in pixels */
#define RH (H * rs)

typedef struct {
    float m[16];
} Mat;
typedef struct {
    float cx, cy, cz, cw, r, g, b, s, t, vx, vy, vz;
} Vtx; /* clip position, colour, texcoord, and the view space position (for the GPU lighting) */
typedef struct {
    int n;
    float x[MAX_VERTS], y[MAX_VERTS], z[MAX_VERTS], iw[MAX_VERTS], r[MAX_VERTS], g[MAX_VERTS], b[MAX_VERTS], s[MAX_VERTS], t[MAX_VERTS],
        vx[MAX_VERTS], vy[MAX_VERTS], vz[MAX_VERTS];
    uint32_t attr, tex, pltt;
    const HdTex *hd;
} Poly;
#define Poly_ Poly
typedef struct {
    float r[9], t[3];
    int n;
} RotEntry;
/* a material (data/materials.txt): emit > 0 self lit (flames); light > 0 a glow texture, drawn as a flickering halo and a point light
   of that strength; light < 0 a light source that is drawn as usual */
typedef struct {
    uint32_t crc;
    float deshine, spec;
    int hide;
    float light, emit;
    int blue;
} GlMat;
typedef struct {
    uint32_t tp, pl;
    int id;
} GlTexSlot; /* DS texture -> GPU texture id + 1, per frame */

/* ---- the frame (gx.c) ---- */
extern Poly polys[MAX_POLYS];
extern int npolys;
extern RotEntry rot_tab[128];
extern int n_rot;        /* model-view rotations seen this frame and how many polygons used each */
extern Mat proj;         /* current projection matrix */
extern Mat frame_proj;   /* projection in force when the first polygon of the frame was emitted */
extern int rs, hd_color; /* render scale (internal resolution = 256*rs x 192*rs), 8-bit colour path */
extern int fw;           /* width of the current render target in pixels: 256 * rs, or WIDE_W * rs for the widescreen 3D scene */
extern int wide_cfg;
extern int gl_mode;         /* -1 not decided, 0 software, 1 GPU */
extern uint32_t swap_param; /* SWAP_BUFFERS parameter: bit0 manual translucent sorting, bit1 w-buffering */
extern unsigned box_tests, box_pass;
void gx_setup(void);
int wide_now(void);

/* ---- pictures and their schedule (gx.c storage, used by gx_frame.c, gx_interp.c, gx_gl.c, gx_raster.c) ---- */
enum { POOL = 8 };
typedef struct {
    unsigned tick;
    int slot;
} PresentSlot;
extern uint32_t *frame_buf, *front_buf, low_buf[W * H];
extern uint32_t *pool_front[POOL], pool_low[POOL][W * H];
extern int pool_next, fin_slot;
extern PresentSlot pq[8];
extern int pq_n;
extern pthread_mutex_t fb_mtx;
extern Poly *prev_polys, *cur_copy;
extern int prev_n, have_prev;
extern unsigned last_swap_frame;
extern float *depth_buf;

/* ---- gx_frame.c ---- */
void render_polys(void);
void render_polys_inner(void);

/* ---- gx_interp.c ---- */
extern unsigned g_matched;
int interp_on(void);
void interp_polys(Poly *out, const Poly *pv, int npv, int n, float t);

/* ---- gx_texture.c ---- */
extern GlTexSlot gl_tcache[1024];
uint16_t tex16(uint32_t a);
uint32_t texel(uint32_t tp, uint32_t pl, int ix, int iy);
const HdTex *hd_for(uint32_t tp, uint32_t pl);
int gl_texture_for(const Poly *p);
uint32_t gl_poly_crc(const Poly *p, int *ok);
const GlMat *gl_material_for(const Poly *p);

/* ---- gx_raster.c ---- */
extern uint32_t g_dcnt, g_atref, g_toon[32]; /* registers read once per frame (the bands are rasterized in parallel) */
void render_bands(uint32_t col, float cz);

/* ---- gx_light.c ---- */
extern float gl_light_strength; /* 0 = off, -1 = not read yet */
extern float gl_sun_texel, gl_sun[3];
extern float gl_nrm[MAX_POLYS][MAX_VERTS][3];
void gl_update_sun(void);
void gl_sun_matrix(float *m16);
void gl_normals(void);

/* ---- gx_gl.c ---- */
extern int fin_target;       /* 1: finish_frame fills the held new frame instead of the displayed one */
extern int gl_reuse_normals; /* the halfway frame uses the normals of the new frame (same polygon order) */
void finish_frame(void);
int render_gl(uint32_t col, float cz);
int gl_active(void);

/* ---- gx_debug.c ---- */
void dump_polys(void);
void flicker_log(void);
void camera_log(void);

#endif

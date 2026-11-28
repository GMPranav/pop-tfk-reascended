/* GPU back end of the 3D engine (glr.c): draws the polygon list that gx.c assembled with OpenGL 3.3 instead of the software rasterizer */
#ifndef PC_GLR_H
#define PC_GLR_H
#include <stdint.h>
#include "texhd.h"

typedef struct {
    float x, y, z, w, r, g, b, s, t, nx, ny, nz, vx, vy, vz;
} GlrVtx; /* clip coordinates (ndc * w), colour 0..31, texcoord in 1/16 texel */
typedef struct {
    int first, count; /* vertices (triangle list) */
    int tex, tw, th;  /* texture id (-1 = untextured) and the DS texture size (texcoords are in texels of that size) */
    int wf;           /* bit0 repeat S, bit1 repeat T, bit2 flip S, bit3 flip T */
    int pmode;        /* 0 modulate, 1 decal */
    int pass;         /* 0 opaque pixels only, 1 translucent polygon, 2 partly transparent texels of an opaque polygon */
    int depth_write, depth_eq;
    float palpha;        /* polygon alpha 0..31 */
    int pid;             /* polygon id (attr bits 24-29): shadows do not fall on polygons with their own id */
    float deshine, spec; /* material: suppress the highlight painted into the texture, add a real specular reflection */
    int lit;             /* apply the scene lighting (normals in the vertices) */
} GlrBatch;
typedef struct {
    int nv, nb, w, h; /* vertex / batch counts, render target size in pixels */
    const GlrVtx *v;
    const GlrBatch *b;
    float clear[4], clear_depth; /* straight colour 0..1, alpha, depth 0..1 (window z) */
    float proj[16];              /* the scene's projection (row vector convention, as the DS stores it) for the screen space effects */
    float sun_vp[16];            /* view space -> sun shadow map clip space (column major) */
    float sun_dir[3];            /* direction to the sun in view space (fixed in the level, so it turns with the camera) */
    float sun_texel;             /* world size of one shadow map texel (normal offset of the shadow lookup) */
    float baked;                 /* how much of the baked vertex shading is kept on lit polygons (1 = all, 0 = none) */
    int aa;                      /* post-process anti-aliasing (FXAA) */
    float shadow;                /* sun shadow strength 0..1 (0 = off) */
    float ao, ao_radius;         /* ambient occlusion strength 0..1 (0 = off) and radius in DS pixels */
    float light;                 /* lighting strength 0..1 (0 = off) */
    int blend, atest, atref;     /* DISP3DCNT: alpha blending, alpha test and its reference */
    int npl;
    float pl_pos[8][4], pl_col[8][3]; /* point lights (torches): view space position + radius, colour * intensity */
    uint32_t *out;                    /* w*h ARGB pixels, straight alpha, top row first */
} GlrFrame;

int glr_init(void);             /* 1 when a usable GL 3.3 context exists (the context lives on its own thread) */
void glr_begin_frame(void);     /* texture table housekeeping; call before the texture lookups of a frame */
int glr_tex_find(uint64_t key); /* texture id or -1 */
int glr_tex_add(uint64_t key, int w, int h, const uint8_t *rgba); /* RGBA8 straight, copied */
int glr_tex_add_hd(uint64_t key, const HdTex *hd);                /* HD texture with its mip levels (kept by pointer) */
int glr_render(const GlrFrame *f);                                /* 1 on success */
#endif

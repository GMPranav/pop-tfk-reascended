/* Procedural effects of the GPU renderer (gx_fx.c). While gx_gl.c walks the polygons of a frame, the effects take the ones they
   replace or decorate; fx_draw() then adds the effects' own geometry.

     level portal   the textured pad and strips at a level's start / end -> a soft glow, a beam of light and rising motes
     torches        glow textures (materials with light != 0) -> flickering halos and point lights
     gems           polygons of materials with spec > 1 and the coin glints -> soft halos
     boss arena     the laser's textured quads -> a smooth beam; the crystals -> halos that show their phase and hits */
#ifndef PC_GX_FX_H
#define PC_GX_FX_H
#include "gx_internal.h"

/* the vertex and batch lists being built for glr_render() */
typedef struct {
    GlrVtx *vb;
    GlrBatch *bb;
    int nv, nb;
    float pxw; /* width of the picture in DS pixels */
} GlBuild;

typedef struct { /* a halo to draw: a gem, a coin glint, a torch glow or a crystal */
    float cx, cy, x0, x1, y0, y1, z, iw, r, g, b;
    int n;
    float scale, pa;
    int star;
} FxGem;
typedef struct { /* one of the boss arena's crystals: its polygons, gathered by overlap */
    float x0, x1, y0, y1, z, iw, r, g, b;
    int n, nv;
} FxCrystal;
typedef struct { /* the level start / end trigger: [0] the pad on the floor, [1] the beam */
    int n;
    float x0, x1, y0, y1, z, iw, pa, vlo[3], vhi[3], zp[5], ip[3];
    double m[12];
} FxPortal;
typedef struct { /* a glow texture of this frame: a point light (view space) and its halo (screen) */
    float cx, cy, vx, vy, vz, rv, str, ph;
    int gi;
    float sx0, sx1, sy0, sy1, vlo[3], vhi[3], zz, iw, r, g, b;
    int nv, glowq, star;
} FxTorch;
typedef struct { /* the axis of the arena's laser */
    int n, nc;
    double sx, sy, sxx, sxy, syy;
    float z, iw, r, g, b, tmin, tmax, dx, dy, mx, my;
} FxLaser;

typedef struct {
    FxGem gem[48];
    int ngem;
    FxCrystal agem[8];
    int ngem_a;
    FxPortal ptl[2];
    FxTorch torch[16];
    int ntorch;
    float flick[16]; /* this frame's flicker of each torch */
    FxLaser las;
    int laser_on;
    float spk[32][2]; /* the sparkle quads of the laser's texture: they circle the crystal whose phase is active */
    int nspk;
} GxFx;

void fx_begin(GxFx *fx); /* before the polygons: finds the arena's laser and sparkles */

/* per polygon, in this order; a 1 means the polygon is replaced and must not be drawn */
int fx_portal_poly(GxFx *fx, const Poly *p, uint32_t tcrc, int cok);
void fx_crystal_poly(GxFx *fx, const Poly *p);
int fx_light_poly(GxFx *fx, const Poly *p, const GlMat *mat, float pxw);
void fx_gem_poly(GxFx *fx, const Poly *p, const GlMat *mat, int bpass);

void fx_draw(GxFx *fx, GlBuild *out);              /* after the polygons: the effects' geometry */
void fx_point_lights(const GxFx *fx, GlrFrame *f); /* the torches' lights for the shader */

#endif

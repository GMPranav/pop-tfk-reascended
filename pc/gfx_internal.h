/* What the modules of the 2D compositor share. The rest of the port calls pc_gfx_render_frame() (pc_layout.h).

     gfx2d.c      the DS 2D engines: backgrounds, sprites, blending, the display capture unit
     gfx_frame.c  one frame: both engines to the two screens, the layout class of the scene, the fade between layouts
     gfx_arena.c  the boss arena: when its two cameras take the two screens, and what the screens show then
     gfx_debug.c  the compositor's traces, dumps and the arena overlay */
#ifndef PC_GFX_INTERNAL_H
#define PC_GFX_INTERNAL_H
#include "pc.h"
#include "pc_layout.h"
#include "pc_gx.h"
#include "pc_util.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { W = 256, H = 192 };
enum { MAXN = 4, MAXW = 342 }; /* widest output: the 16:9 scene, 342 DS pixels wide */

typedef struct {
    uint32_t reg_base;
    uint32_t bg_vram, obj_vram;
    const uint8_t *pal, *oam;
    int is_a;
    uint32_t *out;
} Engine;

/* the arena's state, brought up to date once per frame by arena_update() */
typedef struct {
    int any;        /* the game's dual screen routine is on and the screens swapped recently */
    int flag;       /* that routine's switch itself, this frame */
    int cut;        /* the game variable that is 1 in the end cutscene of the fight */
    int skulls;     /* how many of the boss's hit point skulls are on screen */
    int warm;       /* two screen mode has just started: only the bottom screen is shown until both pictures exist */
    int dual_left;  /* frames the two screen mode still holds (> 0: on) */
    unsigned swaps; /* bit k: the engines changed screens k frames ago */
} GfxArena;
extern GfxArena gfx_arena;

/* one composed frame, as the steps of gfx_frame.c see it */
typedef struct {
    Engine a, b;
    uint32_t *buf_a;         /* engine A's picture, ow x H*N */
    uint32_t *upper, *lower; /* the two screens */
    int N, np;               /* render scale, pixels of a DS screen at that scale */
    int ow, wide;            /* width of engine A's picture; wider than a DS screen */
    int widecfg, scene3d, a_top, dual;
    uint32_t pow; /* POWCNT */
} GfxFrame;

/* ---- gfx2d.c ---- */
extern int g_hud_only;              /* render only engine A's sprites, on a transparent backdrop (the arena's HUD) */
extern int cap_ok[4];               /* a render resolution copy of a display capture into VRAM bank k is valid */
extern double sprite_ms, pf_acc[6]; /* host time per part, for PC_PERF */
extern int pf_n;
uint32_t r32(const Engine *e, uint32_t off); /* the engine's registers */
uint16_t r16(const Engine *e, uint32_t off);
uint8_t vram8(uint32_t a);
void render_engine(Engine *e, int N, uint32_t *dst, int ow); /* one engine's picture, ow x H*N */
void display_capture(const uint32_t *src, int ow, int N);    /* DISPCAPCNT, after engine A drew */

/* ---- gfx_arena.c ---- */
void arena_update(const Engine *a, uint32_t pow, int a_top); /* before the engines are drawn */
void arena_screens(const GfxFrame *f);                       /* two screen mode: each screen from its camera */
void arena_cutscene(const GfxFrame *f);                      /* the fight's cutscenes: one picture on one screen */

/* ---- gfx_debug.c ---- */
void trace_frame(const GfxFrame *f);
void dump_dual(const GfxFrame *f);
void draw_arena_overlay(const GfxFrame *f);
void dump_swaps(const GfxFrame *f);
void dump_ram(const GfxFrame *f);
void trace_layout(const GfxFrame *f, int cur_mode);

#endif

/* Widescreen: the game builds its projection with MTX_PerspectiveW (fov, aspect = 4:3, ...) every frame from the camera, and culls the scene
   objects against the frustum that belongs to that camera. Rendering a wider picture is not enough: whatever the game culls at the 4:3
   boundary would pop in and out at the edges of the wide picture. So while the 3D scene runs 16:9, the perspective call itself is widened
   (aspect 4:3 -> 16:9): the projection matrix, and everything the game derives from it, then covers the wider view, and the rasterizer maps
   the wider clip volume onto the wider viewport at the same pixel scale (gx.c, pc_persp_patched). */
#include "pc.h"
#include "pc_gx.h"
#include "pc_layout.h"
#include "pc_input.h"
#include "lifted_syms.h"
#include <stdlib.h>

/* void MTX_PerspectiveW(fx32 fovSin, fx32 fovCos, fx32 aspect, fx32 near, fx32 far, fx32 scale, MtxFx44 *mtx) */
static void persp_widen(Cpu *c) {
    int32_t aspect = (int32_t)c->r[2];
    pc_persp_patched = 0;
    if (pc_env->trace_persp) {
        static int n;
        if (n++ < 6)
            fprintf(stderr, "[persp] frame %u aspect %d 3d %d\n", pc_frame, (int)aspect, (int)(pc_io_reg32(0x04000000) & 8));
    }
    if (pc_screen_mode() == 2 && !pc_env->nopersp && (pc_io_reg32(0x04000000) & 8) &&
        ((aspect > 5300 && aspect < 5600) ||
         (aspect > 7100 && aspect < 7500))) { /* the game's 4:3 (0x1555), or the 16:9 the camera constructor set */
        if (aspect < 6000)
            c->r[2] = (uint32_t)(aspect * 4 / 3); /* 4/3 * 4/3 = 16/9 */
        pc_persp_patched = 1;
    }
    rt_call_original(c, SYM_MTX_PerspectiveW);
}

/* Camera constructor (func_02099124): the camera object keeps its aspect ratio at +0xbc (0x1554 = 4:3); the projection AND the game's culling
   read it, so it is set to 16:9 (0x1c71) for the whole run in widescreen mode */
static void camera_ctor(Cpu *c) {
    uint32_t self = c->r[0];
    rt_call_original(c, SYM_func_02099124);
    if (pc_env->trace_persp)
        fprintf(stderr, "[cam] ctor %08x\n", self);
    if (pc_screen_mode() == 2 && !pc_env->nopersp)
        rt_wr32(self + 0xbc, 0x1c71);
}

/* the projection setup (func_020b07a4, r0 = the view camera: fov +0xf0, aspect +0xf4, near +0x68, far +0x6c): the aspect of the object itself is widened,
   so that whatever else the game derives from the camera (culling) sees the wider view as well */
static void camera_project(Cpu *c) {
    uint32_t self = c->r[0];
    if (pc_screen_mode() == 2 && !pc_env->nopersp && (pc_io_reg32(0x04000000) & 8)) {
        int32_t a = (int32_t)rt_rd32(self + 0xf4);
        if (a > 5300 && a < 5600)
            rt_wr32(self + 0xf4, 0x1c71);
    }
    if (pc_env->trace_persp) {
        static int n;
        if (n++ < 3) {
            fprintf(stderr, "[cam] project obj %08x fov %d aspect %d near %d far %d bc %d\n", self, (int)rt_rd32(self + 0xf0),
                    (int)rt_rd32(self + 0xf4), (int)rt_rd32(self + 0x68), (int)rt_rd32(self + 0x6c), (int)rt_rd32(self + 0xbc));
        }
    }
    if (pc_env->testaspect)
        rt_wr32(self + 0xf4, (uint32_t)atoi(pc_env->testaspect));
    if (pc_env->testfov)
        rt_wr32(self + 0xf0, (uint32_t)atoi(pc_env->testfov));
    rt_call_original(c, SYM_func_020b07a4);
}

/* void TP_GetCalibratedResult(TPData *out): the touch panel itself only reports 0..255; with the wide picture the pen may be on the side areas,
   so the unclamped x is written over the calibrated result (the game's hit tests then see positions beyond the 4:3 area) */
static void tp_result(Cpu *c) {
    uint32_t out = c->r[0];
    rt_call_original(c, SYM_TP_GetCalibratedResult);
    PcInput in = pc_input_effective();
    if (pc_screen_mode() == 2 && in.touch_down && rt_rd16(out + 4) && (in.touch_x < 0 || in.touch_x > 255))
        rt_wr16(out, (uint16_t)(in.touch_x < 0 ? 0 : in.touch_x));
    if (pc_env->trace_touch && in.touch_down)
        fprintf(stderr, "[tp] x=%d out=%u\n", in.touch_x, rt_rd16(out));
}

static void rect_trace(Cpu *c) {
    uint32_t r = c->r[0], p = c->r[1];
    fprintf(stderr, "[rect] f%u pt@%08x rect@%08x top %d left %d bottom %d right %d? pt (%d,%d)\n", pc_frame, p, r, (int)rt_rd32(r + 4),
            (int)rt_rd32(r + 8), (int)rt_rd32(r + 0xc), (int)rt_rd32(r + 0x10), (int)rt_rd32(p), (int)rt_rd32(p + 4));
    rt_call_original(c, 0x0201dcac);
}

void hle_init_widescreen(void) {
    if (pc_env->trace_rect)
        hle_register(0x0201dcac, rect_trace);
    hle_register(SYM_TP_GetCalibratedResult, tp_result);
    hle_register(SYM_func_020b07a4, camera_project);
    hle_register(SYM_MTX_PerspectiveW, persp_widen);
    hle_register(SYM_func_02099124, camera_ctor);
}

/* The boss arena: when its two cameras take the two screens, and what the screens show then (see docs/DECOMP.md, "Boss arena"). */
#include "gfx_internal.h"

GfxArena gfx_arena;
static unsigned arena_swap_f;
static unsigned arena_flag_f; /* the switch was on within the last 30 frames: it blinks off for a frame at a time in the cutscenes too */

void arena_update(const Engine *a, uint32_t pow, int a_top) {
    /* the boss arena swaps the engines between the screens every frame (see display_capture): the 16:9 scene layout cannot follow that, so the classic two screen layout is used
       from the first swap until the screens have stayed put for a second */
    static int last_top = -1;
    {
        gfx_arena.swaps <<= 1;
        if (last_top >= 0 && last_top != a_top) {
            gfx_arena.swaps |= 1;
            arena_swap_f = pc_frame;
        }
        last_top = a_top;
        /* The game's own switch: the SDK's per-vblank dual screen routine (the interrupt handler at 0x0208a91c) runs only while the display manager (pointer at 0x02144764) is in mode 1 with its swap byte
         set. The fight's end cutscene clears it, so the one screen layout comes back at once, and the two screen layout when the game turns the routine on again. Until that switch has been seen once
         (it should be on in the arena), the swapping itself is used as before. */
        static int flag_seen;
        uint32_t mgr = pc_peek32(0x02144764u);
        int flag = mgr >= 0x02000000u && mgr < 0x02400000u && pc_peek32(mgr + 0x4c) == 1 && ((pc_peek32(mgr + 0x48) >> 16) & 0xff) != 0;
        if (flag)
            flag_seen = 1;
        gfx_arena.flag = flag;
        if (flag)
            arena_flag_f = pc_frame;
        gfx_arena.any =
            (flag || pc_frame - arena_flag_f < 30) &&
            pc_frame - arena_swap_f <
                90; /* (and the screens swapped within the last 1.5 s: after the fight the switch may stay set while nothing swaps any more) */
        { pc_gx_arena = gfx_arena.any; }
        int n = __builtin_popcount(gfx_arena.swaps & 0xffff),
            swapping = n >= 3 || ((pow & 2) && ((pc_io_reg32(0x04000064) & 0x80000000u) || ((r32(a, 0) >> 16) & 3) == 2));
        int topcam = pc_frame - pc_gx_topcam_frame < 24;
        /* The boss's hit point skulls (the first sprites of the main engine, at the right edge) are on screen throughout the fight and gone in the cutscene after it, while the game's registers keep swapping the screens
         exactly as before: they are the only sign of the cutscene there is. */
        static int skull_t;
        int skulls = 0;
        for (int q = 0; q < 4; q++) {
            const uint8_t *o = a->oam + q * 8;
            unsigned a0 = o[0] | (o[1] << 8), a1 = o[2] | (o[3] << 8);
            if (!(!((a0 >> 8) & 1) && ((a0 >> 9) & 1)) && (a0 & 255) < 192 && (a1 & 0x1ff) < 256)
                skulls++;
        }
        gfx_arena.skulls = skulls;
        skull_t = skulls ? 45 : skull_t > 0 ? skull_t - 1 : 0;
        /* A byte of the game's globals that the RAM dumps of the fight and the cutscene after it differ in: 0x02135095 is 0 in the fight and 1 in the cutscene (and 0 again after it). */
        gfx_arena.cut = (pc_peek32(0x02135094u) >> 8) & 0xff;
        static int cut_t;
        cut_t = gfx_arena.cut == 1 ? 20 : cut_t > 0 ? cut_t - 1 : 0;
        if (flag_seen) {
            int live =
                flag && (gfx_arena.swaps & 0xffff) != 0 && topcam && pc_frame - pc_gx_rig_frame < 24 &&
                cut_t ==
                    0; /* the switch stays on in the fight's end cutscene and the screens keep swapping, but the upper camera is gone there; during the fight it drops out for up to 6 frames now and then */
            gfx_arena.dual_left = live ? 10 : gfx_arena.dual_left > 0 ? gfx_arena.dual_left - 1 : 0;
        } else
            gfx_arena.dual_left = swapping ? 60 : gfx_arena.dual_left > 0 ? gfx_arena.dual_left - 1 : 0;
        pc_gx_narrow = gfx_arena.dual_left > 0;
    }
}

void arena_screens(const GfxFrame *f) {
    int N = f->N;
    int np = f->np;
    int dual = f->dual;
    Engine a = f->a;
    uint32_t *upper = f->upper;
    uint32_t *lower = f->lower;
    { /* the boss arena: both screens come from the captures themselves, not from the frame by frame screen swapping (which duplicates a view whenever a frame is late): the bottom view is the latest capture
           of the 3D scene alone (bank 3), the top view the latest capture of the full picture (bank 2, the live frames of the main engine). Until both exist only the bottom screen is shown. */
        static int was_dual, warm_n;
        if (dual && !was_dual) {
            cap_ok[2] = cap_ok[3] = 0;
            pc_gx_cam3d_reset();
            gfx_arena.warm = 1;
            warm_n = 0;
        }
        was_dual = dual;
        if (!dual)
            gfx_arena.warm = 0;
        if (dual) { /* each screen shows the latest 3D frame of its camera, taken from the renderer; the HUD (the main engine's sprites) goes over the upper one */
            const uint32_t *c0 = pc_gx_cam3d(0, 0), *c1 = pc_gx_cam3d(1, 0);
            if (gfx_arena.warm && c0 && c1 && ++warm_n >= 3)
                gfx_arena.warm = 0;
            for (int scr = 0; scr < 2; scr++) {
                uint32_t *dst = scr ? lower : upper;
                const uint32_t *src = scr ? c0 : c1;
                if (!src || (scr == 0 && gfx_arena.warm)) {
                    memset(dst, 0, (size_t)np * 4);
                    continue;
                }
                for (int q = 0; q < np; q++) {
                    uint32_t c = src[q], al = c >> 24;
                    dst[q] = al == 255 ? c
                                       : 0xff000000u | ((((c >> 16) & 255) * al / 255) << 16) | ((((c >> 8) & 255) * al / 255) << 8) |
                                             ((c & 255) * al / 255);
                }
            }
            if (!gfx_arena.warm && c1) {
                static uint32_t hud[W * H * MAXN * MAXN];
                g_hud_only = 1;
                render_engine(&a, N, hud, W * N);
                g_hud_only = 0;
                for (int q = 0; q < np; q++) {
                    uint32_t c = hud[q], al = c >> 24;
                    if (!al)
                        continue;
                    if (al == 255) {
                        upper[q] = c;
                        continue;
                    }
                    uint32_t d = upper[q];
                    upper[q] = 0xff000000u | ((((c >> 16) & 255) * al + ((d >> 16) & 255) * (255 - al)) / 255 << 16) |
                               ((((c >> 8) & 255) * al + ((d >> 8) & 255) * (255 - al)) / 255 << 8) |
                               (((c & 255) * al + (d & 255) * (255 - al)) / 255);
                }
            }
        }
    }
}

void arena_cutscene(const GfxFrame *f) {
    int np = f->np;
    int widecfg = f->widecfg;
    int dual = f->dual;
    uint32_t *upper = f->upper;
    uint32_t *lower = f->lower;
    { /* the game's dual screen routine runs but the two cameras are not one rig (the opening and the ending cutscene of the fight, and the moments before the rig is found): the cutscene's own picture is the
           capture of the 3D scene (bank 3), shown alone on one screen; the other capture is the old arena and is not shown. */
        static int was_flag;
        if (gfx_arena.any && !was_flag)
            cap_ok[3] = 0;
        was_flag = gfx_arena.any;
        if (gfx_arena.any && !dual && widecfg) {
            const uint32_t *ct = pc_gx_cut3d();
            if (ct)
                for (int q = 0; q < np; q++) {
                    uint32_t c = ct[q], al = c >> 24;
                    lower[q] = al == 255 ? c
                                         : 0xff000000u | ((((c >> 16) & 255) * al / 255) << 16) | ((((c >> 8) & 255) * al / 255) << 8) |
                                               ((c & 255) * al / 255);
                }
            else
                memset(lower, 0, (size_t)np * 4);
            memset(upper, 0, (size_t)np * 4);
        }
    }
}

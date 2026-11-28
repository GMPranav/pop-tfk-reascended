/* One frame of the screens: both 2D engines, the layout class of the scene and the fade between layouts. */
#include "gfx_internal.h"
#include <pthread.h>

static int is_blank(const uint32_t *p, int n) { /* every pixel (nearly) black */
    for (int i = 0; i < n; i++)
        if ((p[i] & 0xf8f8f8u) != 0)
            return 0;
    return 1;
}

/* Both screens at pc_gx_scale() times the DS resolution plus the layout class of the scene: a 3D scene on the main screen is shown 16:9 (the 3D
   frame is wider and the 2D layers sit in its centre); otherwise a screen that is completely black is left out (Ubisoft logo: only the top
   screen, loading: only the bottom), else both. The class changes only after the new one was seen for a few frames. */
static void render_frame(uint32_t *upper, uint32_t *lower, PcFrameInfo *info) {
    static uint32_t buf_a[MAXW * H * MAXN * MAXN], buf_b[W * H * MAXN * MAXN];
    static int cur_mode = PC_LAYOUT_BOTH, cand = -1, cand_n;
    int N = pc_gx_scale(), np = W * H * N * N, smode = pc_screen_mode(), widecfg = smode >= 1;
    uint32_t pow = pc_io_reg32(0x04000304);
    static uint8_t oam[sizeof pc_oam];
    memcpy(
        oam, pc_oam,
        sizeof oam); /* the guest keeps running while the frame is drawn: every pass must see the same sprites (their sizes bound the picture buffers) */
    Engine a = {0x0000, 0x06000000, 0x06400000, pc_pal, oam, 1, 0};
    Engine b = {0x1000, 0x06200000, 0x06600000, pc_pal + 0x400, oam + 0x400, 0, 0};
    int a_top = (pow & 0x8000) != 0;
    arena_update(&a, pow, a_top);
    int dual = gfx_arena.dual_left > 0;
    if (dual)
        a_top =
            !a_top; /* the arena's swap bit reaches the picture one frame late here: with the screens as the game sets them its two views come out upside down
                                                                      (hall below the door area) */
    int scene3d = (pow & 2) && (r32(&a, 0) & 8) && ((r32(&a, 0) >> 16) & 3) == 1 && widecfg && !dual && !gfx_arena.any,
        ow =
            W *
            N; /* (a 3D scene is on show only while the main engine displays its graphics: in VRAM display mode the 3D bit is just left set, as after the fight's end) */
    if (scene3d && smode == 2 && pc_gx_width() > W * N)
        ow = pc_gx_width();
    static double t_a, t_b;
    static int t_n;
    struct timespec pt0, pt1, pt2;
    clock_gettime(CLOCK_MONOTONIC, &pt0);
    if (pow & 2)
        render_engine(&a, N, buf_a, ow);
    else {
        ow = W * N;
        for (int i = 0; i < np; i++)
            buf_a[i] = 0xff000000u;
    }
    clock_gettime(CLOCK_MONOTONIC, &pt1);
    if (pow & 0x200)
        render_engine(&b, N, buf_b, W * N);
    else
        for (int i = 0; i < np; i++)
            buf_b[i] = 0xff000000u;
    clock_gettime(CLOCK_MONOTONIC, &pt2);
    if (pc_env->perf && ++pf_n % 120 == 0) {
        fprintf(stderr, "[perf] per frame, both engines: init %.2f, layers+sprites %.2f, side areas %.2f, blend %.2f ms\n", pf_acc[0] / 120,
                pf_acc[1] / 120, pf_acc[2] / 120, pf_acc[3] / 120);
        memset(pf_acc, 0, sizeof pf_acc);
    }
    {
        pc_perf_ea += (pt1.tv_sec - pt0.tv_sec) * 1000.0 + (pt1.tv_nsec - pt0.tv_nsec) / 1e6;
        pc_perf_eb += (pt2.tv_sec - pt1.tv_sec) * 1000.0 + (pt2.tv_nsec - pt1.tv_nsec) / 1e6;
    }
    if (pc_env->perf) {
        t_a += (pt1.tv_sec - pt0.tv_sec) * 1000.0 + (pt1.tv_nsec - pt0.tv_nsec) / 1e6;
        t_b += (pt2.tv_sec - pt1.tv_sec) * 1000.0 + (pt2.tv_nsec - pt1.tv_nsec) / 1e6;
        if (++t_n == 120) {
            fprintf(stderr, "[perf] 2D engine A %.2f ms, engine B %.2f ms per frame (scale %d)\n", t_a / t_n, t_b / t_n, N);
            t_a = t_b = 0;
            t_n = 0;
        }
    }
    if (pc_env->perf) {
        static int c;
        if (++c % 120 == 0)
            fprintf(stderr, "[perf] sprites %.2f ms/frame\n", sprite_ms / 120);
        if (c % 120 == 0)
            sprite_ms = 0;
    }
    int wide = ow > W * N;
    if (pow & 2)
        display_capture(buf_a, ow, N);
    GfxFrame f = {a, b, buf_a, upper, lower, N, np, ow, wide, widecfg, scene3d, a_top, dual, pow};
    trace_frame(&f);
    memcpy(a_top ? upper : lower, buf_a, (size_t)ow * H * N * 4);
    memcpy(a_top ? lower : upper, buf_b, (size_t)np * 4);
    dump_dual(&f);
    arena_screens(&f);
    draw_arena_overlay(&f);
    dump_swaps(&f);
    arena_cutscene(&f);
    info->scale = N;
    info->h = H * N;
    info->wide_upper = a_top;
    info->up_w = a_top ? ow : W * N;
    info->lo_w = a_top ? W * N : ow;
    int want;
    if (!widecfg || dual)
        want = dual && gfx_arena.warm && widecfg ? PC_LAYOUT_BOTTOM : PC_LAYOUT_BOTH;
    else if (gfx_arena.any)
        want = PC_LAYOUT_BOTTOM;
    else if (wide)
        want = PC_LAYOUT_WIDE;
    else if (scene3d)
        want = a_top ? PC_LAYOUT_TOP : PC_LAYOUT_BOTTOM; /* 4:3 mode: a 3D scene shows only its screen */
    else {
        int ub = is_blank(upper, info->up_w * info->h), lb = is_blank(lower, info->lo_w * info->h);
        want = ub && lb ? cur_mode : ub ? PC_LAYOUT_BOTTOM : lb ? PC_LAYOUT_TOP : PC_LAYOUT_BOTH;
        if (want == PC_LAYOUT_WIDE)
            want = PC_LAYOUT_BOTH;
    }
    if (want == PC_LAYOUT_WIDE || !widecfg || scene3d || dual || gfx_arena.any) {
        cur_mode = want;
        cand = -1;
    } /* entering / leaving the 3D scene is immediate (the render size changes with it) */
    else if (want == cur_mode)
        cand = -1;
    else if (want == cand) {
        if (++cand_n >= 5) {
            cur_mode = want;
            cand = -1;
        }
    } else {
        cand = want;
        cand_n = 1;
    }
    info->mode = cur_mode;
    { /* a fade in from black after every change of the layout or of the arena state: the changes themselves are abrupt (a different window layout, different cameras) and this hides the first frames */
        static unsigned last_key2 = ~0u;
        static int fade_t;
        unsigned k2 = (unsigned)cur_mode | (unsigned)dual << 4 | (unsigned)gfx_arena.any << 5 | (unsigned)gfx_arena.warm << 6;
        if (k2 != last_key2) {
            last_key2 = k2;
            fade_t = 14;
        }
        if (fade_t > 0) {
            unsigned f = (unsigned)(14 - fade_t) * 256 / 14;
            fade_t--;
            for (int sc = 0; sc < 2; sc++) {
                uint32_t *p2 = sc ? lower : upper;
                size_t n2 = (size_t)(sc ? info->lo_w : info->up_w) * info->h;
                for (size_t q = 0; q < n2; q++) {
                    uint32_t c = p2[q];
                    p2[q] = 0xff000000u | (((c >> 16 & 255) * f >> 8) << 16) | (((c >> 8 & 255) * f >> 8) << 8) | ((c & 255) * f >> 8);
                }
            }
        }
    }
    dump_ram(&f);
    trace_layout(&f, cur_mode);
}

/* The compositor works in static buffers: one frame at a time. (In the window only the frame clock thread draws; in headless runs the guest
   thread, PC_RENDER_ALL, and the main thread, PC_SHOT, may both ask.) */
void pc_gfx_render_frame(uint32_t *upper, uint32_t *lower, PcFrameInfo *info) {
    static pthread_mutex_t one_frame = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&one_frame);
    render_frame(upper, lower, info);
    pthread_mutex_unlock(&one_frame);
}

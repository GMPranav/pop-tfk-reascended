/* Debug wrappers around lifted SDK functions (enabled by environment variables, see docs/DECOMP.md). */
#include "pc.h"
#include "pc_input.h"
#include "lifted_syms.h"
#include <stdlib.h>

static void guest_string(uint32_t addr, char *out, int max) {
    int i = 0;
    for (; i < max - 1; i++) {
        char ch = (char)rt_rd8(addr + i);
        if (!ch)
            break;
        out[i] = ch;
    }
    out[i] = 0;
}

/* BOOL FS_OpenFile(FSFile *file, const char *path) */
static void trace_open_file(Cpu *c) {
    char path[160];
    guest_string(c->r[1], path, sizeof path);
    uint32_t file = c->r[0];
    rt_call_original(c, SYM_FS_OpenFile);
    fprintf(stderr, "[fs] FS_OpenFile(\"%s\") -> %u\n", path, c->r[0]);
    (void)file;
}

/* void TP_GetCalibratedResult(TPData *out): out = { u16 x, y; u8 touch, validity } */
static void trace_tp_result(Cpu *c) {
    uint32_t out = c->r[0];
    rt_call_original(c, SYM_TP_GetCalibratedResult);
    uint32_t x = rt_rd16(out), y = rt_rd16(out + 2), tv = rt_rd16(out + 4), vv = rt_rd16(out + 6);
    static uint32_t last_touch;
    if (tv || last_touch)
        fprintf(stderr, "[tp] frame %u calibrated x=%u y=%u touch=%u validity=%u\n", pc_frame, x, y, tv, vv);
    last_touch = tv;
}
/* TP_SetCalibrateParam(TPCalibrateParam*) */
static void trace_tp_param(Cpu *c) {
    uint32_t p = c->r[0];
    fprintf(stderr, "[tp] SetCalibrateParam: x0=%d dx=%d y0=%d dy=%d\n", (int)rt_rd32(p), (int)rt_rd32(p + 4), (int)rt_rd32(p + 8),
            (int)rt_rd32(p + 12));
    rt_call_original(c, SYM_TP_SetCalibrateParam);
}

/* u64 OS_GetTick(void): returned in r0 (low) / r1 (high) */
static void trace_tick(Cpu *c) {
    static unsigned n;
    rt_call_original(c, SYM_OS_GetTick);
    if (n++ % 4 == 0)
        fprintf(stderr, "[tick] frame %u tick=%08x%08x\n", pc_frame, c->r[1], c->r[0]);
}

/* game touch manager update: r0 = manager object; fields +0x3a..0x40 = current sample, +0x42..0x48 = previous */
static void trace_touchmgr(Cpu *c) {
    uint32_t self = c->r[0];
    static unsigned n;
    rt_call_original(c, SYM_func_02095dcc);
    if (n++ < 4 || (n % 120 == 0)) {
        fprintf(stderr, "[tm] frame %u self=%08x:", pc_frame, self);
        for (int o = 0x30; o < 0x50; o += 2)
            fprintf(stderr, " %04x", rt_rd16(self + o));
        fputc('\n', stderr);
    }
}

/* the prince object's input method (func_0203f000, r0 = this): log the state word at +0x178 when it changes */
static void trace_hero(Cpu *c) {
    uint32_t self = c->r[0];
    static uint32_t last = 0xffff, lastself;
    rt_call_original(c, SYM_func_0203f000);
    uint32_t st = rt_rd16(self + 0x178);
    {
        static int once;
        if (!once++) {
            uint32_t vt = rt_rd32(self);
            fprintf(stderr, "[hero] vtable %08x:", rt_rd32(self));
            for (int o = 0x80; o < 0x230; o += 4)
                fprintf(stderr, " %x=%08x", o, rt_rd32(vt + o));
            fputc('\n', stderr);
        }
    }
    if (pc_env->hero_dump && pc_frame >= (uint32_t)atoi(pc_env->hero_dump) && pc_frame < (uint32_t)atoi(pc_env->hero_dump) + 24) {
        fprintf(stderr, "[herod] f%u st=%u tmr:", pc_frame, st);
        for (int k = 0; k < 7; k++)
            fprintf(stderr, " %d", (int)rt_rd32(self + 0x3c4 + 4 * k));
        fprintf(stderr, " | 2f4:");
        for (int k = 0; k < 6; k++)
            fprintf(stderr, " %d", (int)rt_rd32(self + 0x2f4 + 4 * k));
        fprintf(stderr, " | 330:");
        for (int k = 0; k < 6; k++)
            fprintf(stderr, " %d", (int)rt_rd32(self + 0x330 + 4 * k));
        fprintf(stderr, " | 275=%u 394=%x 370=%d 1ac=%d,%d,%d 1b8=%d\n", rt_rd8(self + 0x275), rt_rd32(self + 0x394),
                (int)rt_rd32(self + 0x370), (int)rt_rd32(self + 0x1ac), (int)rt_rd32(self + 0x1b0), (int)rt_rd32(self + 0x1b4),
                (int)rt_rd32(self + 0x1b8));
    }
    {
        static uint32_t lastmode = 0xffff;
        uint32_t g = rt_rd32(0x0213510c), mode = g ? rt_rd32(g + 0xa8) | (rt_rd32(g + 0x54) << 8) : 0;
        if (mode != lastmode) {
            fprintf(stderr, "[mode] frame %u game mode %u (flags54 %x)\n", pc_frame, mode, g ? rt_rd32(g + 0x54) : 0);
            lastmode = mode;
        }
    }
    if (st != last || self != lastself) {
        fprintf(stderr, "[hero] frame %u this=%08x state=%u\n", pc_frame, self, st);
        last = st;
        lastself = self;
    }
}

static void trace_setstate_impl(Cpu *c, int print);
static void trace_setstate(Cpu *c) {
    trace_setstate_impl(c, pc_env->trace_hero != 0);
}
static void trace_setstate_impl(Cpu *c,
                                int print) { /* func_02026e00(this, state, a, b): who changes the prince's state (lr = the caller) */
    uint32_t self = c->r[0], st = c->r[1], lr = c->r[14], a = c->r[2], b = c->r[3];
    if (!pc_sync_base)
        pc_sync_base = pc_frame;
    {
        static FILE *tf;
        static int tn;
        if (pc_diag() && tn < 6000 &&
            rt_rd16(self + 0x178) !=
                st) { /* game/hero_trace.txt: every state change of every actor (vtable tells the class) and who asked for it */
            if (!tf) {
                tf = pc_trace_open("hero_trace.txt");
            }
            if (tf) {
                fprintf(tf, "f%u this=%08x vt=%08x %u -> %u (r2=%u r3=%u) from %08x\n", pc_frame, self, rt_rd32(self),
                        rt_rd16(self + 0x178), st, a, b, lr);
                fflush(tf);
                tn++;
            }
        }
    }
    if (print && rt_rd16(self + 0x178) != st)
        fprintf(stderr, "[setstate] frame %u this=%08x %u -> %u (r2=%u r3=%u) from %08x\n", pc_frame, self, rt_rd16(self + 0x178), st, a, b,
                lr);
    rt_call_original(c, SYM_func_02026e00);
}

static void trace_roll(Cpu *c) {
    fprintf(stderr, "[roll] frame %u this=%08x from %08x\n", pc_frame, c->r[0], c->r[14]);
    rt_call_original(c, SYM_func_020334f4);
}

static void trace_persp(Cpu *c) { /* MTX_PerspectiveW(fovSin, fovCos, aspect, near, far, scale, mtx) */
    static int n;
    if (n++ < 6)
        fprintf(stderr, "[persp] frame %u fovSin %d fovCos %d aspect %d near %d far %d scale %d lr %08x\n", pc_frame, (int)c->r[0],
                (int)c->r[1], (int)c->r[2], (int)c->r[3], (int)rt_rd32(c->r[13]), (int)rt_rd32(c->r[13] + 4), c->r[14]);
    rt_call_original(c, SYM_MTX_PerspectiveW);
}

/* game/swap_trace.txt: who swaps the screens and who starts the display captures in the boss arena (the game's own screen manager is at 0x02020xxx, singleton 0x02144764) */
static void swap_log(const char *what, Cpu *c) {
    static FILE *tf;
    static unsigned n;
    if (n > 3000)
        return;
    if (!tf) {
        tf = pc_trace_open("swap_trace.txt");
    }
    if (!tf)
        return;
    n++;
    uint32_t mgr = rt_rd32(0x02144764u);
    fprintf(tf, "f%u %s r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x sp0=%08x | mgr=%08x +4c=%u +48=%u +50=%u +54=%u +58=%u\n", pc_frame, what,
            c->r[0], c->r[1], c->r[2], c->r[3], c->r[14], rt_rd32(c->r[13]), mgr, mgr ? rt_rd32(mgr + 0x4c) : 0,
            mgr ? rt_rd32(mgr + 0x48) : 0, mgr ? rt_rd32(mgr + 0x50) : 0, mgr ? rt_rd32(mgr + 0x54) : 0, mgr ? rt_rd32(mgr + 0x58) : 0);
    fflush(tf);
}
static void trace_dispsel(Cpu *c) {
    swap_log("SetDispSelect", c);
    rt_call_original(c, SYM_func_0208a770);
}
static void trace_capstart(Cpu *c) {
    swap_log("CaptureStart", c);
    rt_call_original(c, SYM_func_02020dd4);
}
static void trace_capset(Cpu *c) {
    swap_log("CaptureSetup", c);
    rt_call_original(c, SYM_func_0208a7c8);
}
static void trace_swapoff(Cpu *c) {
    swap_log("SwapOff", c);
    rt_call_original(c, SYM_func_02020ef8);
}

void hle_init_debug(void) {
    if (pc_env->trace_tick)
        hle_register(SYM_OS_GetTick, trace_tick);
    if (pc_env->trace_tp) {
        hle_register(SYM_TP_GetCalibratedResult, trace_tp_result);
        hle_register(SYM_TP_SetCalibrateParam, trace_tp_param);
    }
    if (pc_env->trace_tm)
        hle_register(SYM_func_02095dcc, trace_touchmgr);
    hle_register(SYM_func_02026e00, trace_setstate);
    if (pc_env->trace_hero) {
        hle_register(SYM_func_0203f000, trace_hero);
        hle_register(SYM_func_020334f4, trace_roll);
    }
    if (pc_env->trace_persp)
        hle_register(SYM_MTX_PerspectiveW, trace_persp);
    if (pc_diag()) {
        hle_register(SYM_func_0208a770, trace_dispsel);
        hle_register(SYM_func_02020dd4, trace_capstart);
        hle_register(SYM_func_0208a7c8, trace_capset);
        hle_register(SYM_func_02020ef8, trace_swapoff);
    }
    if (pc_env->trace_fs)
        hle_register(SYM_FS_OpenFile, trace_open_file);
}

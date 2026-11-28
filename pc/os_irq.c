/* Interrupts and time. A 60 Hz frame clock raises VBlank. The guest's own IRQ dispatcher (the SDK interrupt handler in ITCM, whose
   address the game stores at DTCM+0x3ffc) is run on top of the waiting thread, like the CPU would on real hardware.

   The SDK's interrupt *tail* (ITCM 0x01ff8068: wake threads blocked in OS_WaitIrq, pick the highest priority ready thread, swap
   thread contexts using banked registers and SPSR) cannot run as lifted code, so it is replaced here (`irq_tail`) by the same
   algorithm on the host's context switch. Addresses are the ones of this game's build. */
#include "pc.h"
#include "pc_gx.h"
#include "pc_layout.h"
#include "lifted_syms.h"
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

#define DTCM_IRQ_VECTOR 0x027c3ffcu
#define IRQ_STACK 0x027c3f78u
#define IRQ_WAIT_QUEUE 0x027c0060u /* head / tail of threads sleeping in OS_WaitIrq */
#define THREAD_INFO 0x02135e34u    /* +0 reschedule flag (u16), +4 current thread, +8 thread list head, +0xc switch callback */
#define THREAD_STATE 0x64u         /* OSThread: state (1 = ready), next in list +0x68, irq wait masks +0x78/+0x7c, wait link +0x80 */

static jmp_buf *irq_jb;
static Cpu irq_regs;
static uint32_t irq_ctl;

static void irq_tail(Cpu *c) {
    uint32_t t = rt_rd32(IRQ_WAIT_QUEUE);
    if (t) { /* wake every thread that waited for an interrupt */
        do {
            rt_wr32(t + THREAD_STATE, 1);
            rt_wr32(t + 0x78, 0);
            rt_wr32(t + 0x7c, 0);
            uint32_t next = rt_rd32(t + 0x80);
            rt_wr32(t + 0x80, 0);
            t = next;
        } while (t);
        rt_wr32(IRQ_WAIT_QUEUE, 0);
        rt_wr32(IRQ_WAIT_QUEUE + 4, 0);
        rt_wr16(THREAD_INFO, 1);
    }
    if (!rt_rd16(THREAD_INFO))
        return;
    rt_wr16(THREAD_INFO, 0);
    uint32_t next = rt_rd32(THREAD_INFO + 8);
    while (next && rt_rd16(next + THREAD_STATE) != 1)
        next = rt_rd32(next + 0x68);
    uint32_t cur = rt_rd32(THREAD_INFO + 4);
    if (!next || next == cur)
        return;
    uint32_t cb = rt_rd32(THREAD_INFO + 0xc);
    if (cb) {
        c->r[0] = cur;
        c->r[1] = next;
        rt_call(c, cb);
    }
    rt_wr32(THREAD_INFO + 4, next);
    if (cur && irq_jb)
        pc_os_save_irq_context(cur, irq_jb, &irq_regs, irq_ctl); /* the interrupted thread continues when its context is loaded again */
    pc_os_load_context(c, next);
}

void pc_raise_irq(Cpu *c, uint32_t bits) {
    __atomic_fetch_or(pc_irq_if(), bits, __ATOMIC_SEQ_CST);
    if (!pc_irq_ime() || !(pc_irq_ie() & *pc_irq_if()) || (rt_cpsr_ctl & 0x80))
        return;
    uint32_t handler = rt_rd32(DTCM_IRQ_VECTOR);
    if (!handler)
        return;
    {
        static int n;
        if (pc_env->trace_irq && n++ < 60)
            fprintf(stderr, "[irq] frame %u deliver IE=%08x IF=%08x\n", pc_frame, pc_irq_ie(), *pc_irq_if());
    }
    jmp_buf jb;
    jmp_buf *outer_jb = irq_jb;
    Cpu outer_regs = irq_regs;
    uint32_t outer_ctl = irq_ctl;
    uint32_t saved_ctl = rt_cpsr_ctl;
    if (setjmp(jb) == 0) {
        irq_jb = &jb;
        irq_regs = *c;
        irq_ctl = saved_ctl;
        Cpu irq = *c;
        rt_cpsr_ctl = (saved_ctl & ~0x1fu) | 0x92; /* irq mode, irqs masked */
        irq.r[13] = IRQ_STACK;
        irq.r[14] = 0xffff0004u;
        rt_call(&irq, handler);
    }
    irq_jb = outer_jb;
    irq_regs = outer_regs;
    irq_ctl = outer_ctl;
    rt_cpsr_ctl = saved_ctl;
}

uint32_t pc_frame;
uint32_t pc_irq_flag;

void pc_timers_frame(void);
static void set_irq_flag(uint32_t v) {
    __atomic_store_n(&pc_irq_flag, v, __ATOMIC_SEQ_CST);
}

void pc_irq_post(uint32_t bits) {
    if (bits & 1)
        pc_timers_frame(); /* VBlank tick: timer overflows are checked here */
    __atomic_fetch_or(pc_irq_if(), bits, __ATOMIC_SEQ_CST);
    set_irq_flag(1); /* after IF: a thread that sees the flag sees the bits */
}

/* Called from guest loads (rt_rd16/32): the interrupt controller can fire between any two instructions. */
void pc_irq_poll(void) {
    Cpu *c = pc_current_cpu();
    if (!c)
        return;
    set_irq_flag(0); /* before looking at IF: a post that comes in now raises the flag again */
    if (!(pc_irq_ie() & *pc_irq_if()))
        return; /* nothing enabled and pending */
    if (!pc_irq_ime() || (rt_cpsr_ctl & 0x80)) {
        set_irq_flag(1); /* masked for now: keep the flag, try again later */
        return;
    }
    pc_raise_irq(c, 0);
    if (pc_irq_ie() & *pc_irq_if())
        set_irq_flag(1); /* level triggered: more pending sources (the SDK dispatcher serves one per entry) */
}

#ifdef _WIN32
/* 60 Hz frame clock on its own host thread: it only sets the VBlank bit in IF (the guest picks it up at its next load). */
void pc_arm7_alarm_poll(void);
/* The window shows what the screens held at the start of VBlank, not whatever the guest was writing while the host drew (tearing / flicker) */
int pc_snap_enabled;
static uint32_t snap_up[2][PC_FRAME_MAX_W * 192 * 4],
    snap_lo[2][PC_FRAME_MAX_W * 192 * 4]; /* [0] being drawn, [1] shown (up to 4x render scale, widescreen) */
static PcFrameInfo snap_info[2];
static pthread_mutex_t snap_mtx = PTHREAD_MUTEX_INITIALIZER;
double pc_perf_ea, pc_perf_eb, pc_perf_poly_ms, pc_perf_poly_max, pc_perf_win_ms, pc_perf_win_max;
unsigned pc_perf_poly_n, pc_perf_win_n;
/* game/perf_trace.txt: once per second of emulated time, how long the 3D render (on the guest thread), the 2D compose + copies (also on the guest thread) and the window loop (upload, draw, present) took */
static void perf_trace(double snap_ms, double snap_max, unsigned snap_n) {
    static FILE *tf;
    static unsigned lines;
    if (lines > 1200)
        return;
    if (!tf) {
        tf = pc_trace_open("perf_trace.txt");
        if (tf)
            fprintf(tf, "# per second: 3D render / 2D compose+copy (both on the emulation thread) / window loop (other thread): calls, "
                        "average ms, max ms | 3D scale\n");
    }
    if (!tf)
        return;
    lines++;
    fprintf(tf, "t%u 3D %u avg %.1f max %.1f | 2D %u avg %.1f max %.1f | win %u avg %.1f max %.1f | scale %d\n", pc_frame, pc_perf_poly_n,
            pc_perf_poly_n ? pc_perf_poly_ms / pc_perf_poly_n : 0, pc_perf_poly_max, snap_n, snap_n ? snap_ms / snap_n : 0, snap_max,
            pc_perf_win_n, pc_perf_win_n ? pc_perf_win_ms / pc_perf_win_n : 0, pc_perf_win_max, pc_gx_scale());
    fprintf(tf, "    engines: A %.1f ms, B %.1f ms per frame (inside the 2D total)\n", pc_perf_ea / 60, pc_perf_eb / 60);
    pc_perf_ea = pc_perf_eb = 0;
    fflush(tf);
    pc_perf_poly_ms = pc_perf_poly_max = pc_perf_win_ms = pc_perf_win_max = 0;
    pc_perf_poly_n = pc_perf_win_n = 0;
}
void pc_snapshot_take(void) {
    static int perf = -1, cnt;
    static double acc, mx;
    struct timespec t0, t1;
    if (perf < 0)
        perf = pc_env->perf != 0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pc_gfx_render_frame(snap_up[0], snap_lo[0], &snap_info[0]);
    pthread_mutex_lock(&snap_mtx);
    memcpy(snap_up[1], snap_up[0], (size_t)snap_info[0].up_w * snap_info[0].h * 4);
    memcpy(snap_lo[1], snap_lo[0], (size_t)snap_info[0].lo_w * snap_info[0].h * 4);
    snap_info[1] = snap_info[0];
    pthread_mutex_unlock(&snap_mtx);
    {
        static double sa, sm;
        static unsigned sn;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double d = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        sa += d;
        if (d > sm)
            sm = d;
        if (++sn == 60) {
            if (pc_diag())
                perf_trace(sa, sm, sn);
            sa = sm = 0;
            sn = 0;
        }
    }
    if (perf) {
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double d = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        acc += d;
        if (d > mx)
            mx = d;
        if (++cnt == 120) {
            fprintf(stderr, "[perf] 2D compose avg %.2f ms max %.2f ms\n", acc / cnt, mx);
            acc = mx = 0;
            cnt = 0;
        }
    }
}
void pc_snapshot_get(uint32_t *up, uint32_t *lo, PcFrameInfo *info) {
    pthread_mutex_lock(&snap_mtx);
    *info = snap_info[1];
    if (info->h) {
        memcpy(up, snap_up[1], (size_t)info->up_w * info->h * 4);
        memcpy(lo, snap_lo[1], (size_t)info->lo_w * info->h * 4);
    }
    pthread_mutex_unlock(&snap_mtx);
}

volatile double pc_vblank_qpc; /* host time (ms) of the last VBlank tick */
static void *frame_clock(void *arg) {
    (void)arg;
    /* one frame = 560190 bus cycles at 33.513982 MHz = 1/59.8261 s; paced with the performance counter so emulated time (timers, sound
       alarms) keeps the same speed as the audio device and the real clock */
    LARGE_INTEGER freq, t0;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    double slow = pc_env->slowdown ? atof(pc_env->slowdown) : 1.0; /* test aid: stretch emulated time (more host CPU per emulated second) */
    double period = (double)freq.QuadPart * 560190.0 / 33513982.0 * slow, next = (double)t0.QuadPart;
    timeBeginPeriod(1);
    for (;;) {
        next += period;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        double wait_ms = (next - (double)now.QuadPart) * 1000.0 / (double)freq.QuadPart;
        if (wait_ms > 2.0)
            Sleep((DWORD)(wait_ms - 1.0));
        for (;;) {
            QueryPerformanceCounter(&now);
            if ((double)now.QuadPart >= next)
                break;
        }
        if ((double)now.QuadPart - next > period * 8)
            next = (double)now.QuadPart; /* far behind (debugger, suspend): resync */
        pc_frame++;
        pc_sub_cycles = 0;
        if (pc_env->ring_frames)
            rt_ring[rt_ringpos++ & 65535] = 0xf0000000u | pc_frame; /* frame marker in the function trace */
        {
            struct timespec tq;
            clock_gettime(CLOCK_MONOTONIC, &tq);
            pc_vblank_qpc = tq.tv_sec * 1000.0 + tq.tv_nsec / 1e6;
        }
        { pc_gx_tick(); }
        if (pc_snap_enabled)
            pc_snapshot_take();
        pc_irq_post(1);
        pc_snd_quarter();
        for (int q = 1; q < 4; q++) { /* quarter-frame ticks: sound alarms */
            double t = next + period * q / 4.0;
            for (;;) {
                LARGE_INTEGER n2;
                QueryPerformanceCounter(&n2);
                double w = (t - (double)n2.QuadPart) * 1000.0 / (double)freq.QuadPart;
                if (w <= 0)
                    break;
                if (w > 2.0)
                    Sleep((DWORD)(w - 1.0));
            }
            pc_sub_cycles = 560190u * q / 4;
            pc_snd_quarter();
            pc_arm7_alarm_poll();
        }
    }
    return 0;
}
void pc_start_clock(void) {
    if (!pc_det_period) {
        pthread_t th;
        pthread_create(&th, 0, frame_clock, 0);
    }
}
#else
void pc_start_clock(void) {}
#endif

/* OS_Halt / BIOS wait: sleep until an enabled interrupt is deliverable, then run it */
void pc_wait_irq(Cpu *c, uint32_t mask) {
    (void)mask;
    if (pc_env->trace_vw && pc_frame > (unsigned)atoi(pc_env->trace_vw)) {
        static int n;
        if (n++ < 80)
            fprintf(stderr, "[vw] f%u mask %08x lr %08x\n", pc_frame, mask, c->r[14]);
    }
    for (;;) {
        if ((pc_irq_ie() & *pc_irq_if()) && pc_irq_ime()) {
            set_irq_flag(0);
            pc_raise_irq(c, 0);
            return;
        }
        if (pc_det_period) {
            pc_frame++;
            pc_irq_post(1);
            pc_det_vblank();
            continue;
        } /* deterministic mode: time passes instantly while halted */
#ifdef _WIN32
        Sleep(1);
#endif
    }
}

void hle_init_irq(void) {
    hle_register(SYM_func_01ff8068, irq_tail);
}

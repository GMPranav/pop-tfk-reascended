/* Lifted-code runtime: calling guest functions by address, host overrides, tracing. */
#include "pc.h"
#include <stdlib.h>

void (*rt_ovr[0x102000])(Cpu *);
uint32_t rt_ring[65536], rt_ringpos;
uint32_t rt_cpsr_ctl = 0x1f;
uint32_t rt_calls, rt_fault;

/* Replacements of one function stack up: the one registered last runs first, and its rt_call_original() reaches the one
   registered before it, and finally the lifted code. rt_ovr[] holds the one that is next to run. */
static struct {
    uint32_t addr;
    HleFn fn, below;
} hooks[128];
static int n_hooks;

static HleFn hook_below(uint32_t addr, HleFn fn) {
    for (int i = 0; i < n_hooks; i++)
        if (hooks[i].addr == addr && hooks[i].fn == fn)
            return hooks[i].below;
    return 0;
}

void hle_register(uint32_t addr, HleFn fn) {
    HleFn *slot = &rt_ovr[(addr - 0x01ff8000u) >> 2];
    for (HleFn f = *slot; f; f = hook_below(addr, f))
        if (f == fn)
            return; /* registered already */
    if (n_hooks == (int)(sizeof hooks / sizeof hooks[0])) {
        fprintf(stderr, "[hle] too many replacements, %08x not registered\n", addr);
        return;
    }
    hooks[n_hooks].addr = addr;
    hooks[n_hooks].fn = fn;
    hooks[n_hooks++].below = *slot;
    *slot = fn;
}

/* Overlays ov000..ov003 are linked at one shared address, so each has its own table; the one that is currently loaded is found
   by comparing guest RAM with the overlay images. */
static const RtEntry *const ov_tab[4] = {rt_table_ov000, rt_table_ov001, rt_table_ov002, rt_table_ov003};
static const uint32_t *const ov_len[4] = {&rt_table_ov000_len, &rt_table_ov001_len, &rt_table_ov002_len, &rt_table_ov003_len};
uint8_t *pc_ov_image[4];
uint32_t pc_ov_size[4];
int pc_cur_ov = -1;
#define OV_BASE 0x02148bc0u

static int ov_holds(int ov, uint32_t addr, uint32_t n) {
    uint32_t off = addr - OV_BASE;
    if (!pc_ov_image[ov] || off + n > pc_ov_size[ov])
        return 0;
    for (uint32_t i = 0; i < n; i++)
        if (pc_ram[(addr - 0x02000000u + i) & (PC_RAM_SIZE - 1)] != pc_ov_image[ov][off + i])
            return 0;
    return 1;
}
static const RtEntry *ov_find(const RtEntry *t, uint32_t n, uint32_t addr) {
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t m = (lo + hi) / 2;
        if (t[m].addr == addr)
            return &t[m];
        if (t[m].addr < addr)
            lo = m + 1;
        else
            hi = m;
    }
    return 0;
}
static int ov_call(Cpu *c, uint32_t addr) {
    int ov = -1;
    if (pc_cur_ov >= 0 && ov_holds(pc_cur_ov, addr, 16))
        ov = pc_cur_ov;
    else {
        for (int i = 0; i < 4; i++)
            if (ov_holds(i, addr, 64) || ov_holds(i, addr, 16)) {
                ov = i;
                break;
            }
        if (ov >= 0) {
            pc_cur_ov = ov;
            fprintf(stderr, "[rt] overlay ov%03d is loaded (first call at %08x)\n", ov, addr);
        }
    }
    if (ov < 0)
        return 0;
    const RtEntry *e = ov_find(ov_tab[ov], *ov_len[ov], addr);
    if (!e)
        return 0;
    e->fn(c);
    return 1;
}

/* PC_TRACE_FN=addr,addr,...: log arguments of calls to the listed guest functions, then run the original */
static uint32_t trace_fn[16];
static int trace_n;
void rt_call_original(Cpu *c, uint32_t addr) {
    HleFn *slot = &rt_ovr[(addr - 0x01ff8000u) >> 2], running = *slot;
    *slot = hook_below(addr, running);
    rt_call(c, addr);
    *slot = running;
}
#define TRACE_HOOK(N)                                                                                                                      \
    static void trace_hook##N(Cpu *c) {                                                                                                    \
        fprintf(stderr, "[fn %08x f%u] r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x sp=%08x\n", trace_fn[N], pc_frame, c->r[0], c->r[1],        \
                c->r[2], c->r[3], c->r[14], c->r[13]);                                                                                     \
        rt_call_original(c, trace_fn[N]);                                                                                                  \
    }
TRACE_HOOK(0)
TRACE_HOOK(1)
TRACE_HOOK(2) TRACE_HOOK(3) TRACE_HOOK(4) TRACE_HOOK(5) TRACE_HOOK(6) TRACE_HOOK(7) void pc_trace_functions(const char *list) {
    static void (*hooks[8])(Cpu *) = {trace_hook0, trace_hook1, trace_hook2, trace_hook3,
                                      trace_hook4, trace_hook5, trace_hook6, trace_hook7};
    while (*list && trace_n < 8) {
        char *end;
        uint32_t a = (uint32_t)strtoul(list, &end, 16);
        if (end == list)
            break;
        trace_fn[trace_n] = a;
        hle_register(a, hooks[trace_n++]);
        list = *end == ',' ? end + 1 : end;
    }
}

void rt_call(Cpu *c, uint32_t addr) {
    uint32_t lo = 0, hi = rt_table_len;
    addr &= ~1u;
    if (addr >= OV_BASE && addr < OV_BASE + 0x60000u) {
        rt_calls++;
        if (ov_call(c, addr))
            return;
        goto fail;
    }
    rt_calls++;
    if (addr - 0x01ff8000u < 0x408000u && rt_ovr[(addr - 0x01ff8000u) >> 2]) {
        rt_ovr[(addr - 0x01ff8000u) >> 2](c);
        return;
    }
    while (lo < hi) {
        uint32_t m = (lo + hi) / 2;
        if (rt_table[m].addr == addr) {
            rt_table[m].fn(c);
            return;
        }
        if (rt_table[m].addr < addr)
            lo = m + 1;
        else
            hi = m;
    }
fail:
    rt_fault++;
    if (rt_fault <= 20)
        fprintf(stderr, "[rt] call to unknown address %08x (recent: %08x %08x %08x)\n", addr, rt_ring[(rt_ringpos - 1) & 1023],
                rt_ring[(rt_ringpos - 2) & 1023], rt_ring[(rt_ringpos - 3) & 1023]);
}
static int is_entry(uint32_t addr) {
    uint32_t lo = 0, hi = rt_table_len;
    while (lo < hi) {
        uint32_t m = (lo + hi) / 2;
        if (rt_table[m].addr == addr)
            return 1;
        if (rt_table[m].addr < addr)
            lo = m + 1;
        else
            hi = m;
    }
    return 0;
}
/* A computed branch (bx rN, mov pc, rN, ldr pc, [..], pop {pc}). If the target is our own return address it is a plain return.
   Otherwise it is a tail jump: run the target; when lr was changed before the jump to another function (the SDK's IRQ handler does
   `lr = tail; bx handler`) the target "returns" into that function, so continue there. */
void rt_jump3(Cpu *c, uint32_t lr0, uint32_t addr) {
    uint32_t lr = c->r[14];
    if ((rt_cpsr_ctl & 0x1f) == 0x12 && pc_env->trace_jump)
        fprintf(stderr, "[jump] irq-mode jump to %08x (lr0 %08x lr %08x)\n", addr, lr0, lr);
    if (addr == lr0 || addr == lr0 - 4 || addr == 0)
        return; /* lr-4: return from an interrupt handler (subs pc, lr, #4) */
    rt_call(c, addr);
    if (lr != lr0 && is_entry(lr & ~1u))
        rt_call(c, lr);
}
void rt_swi(Cpu *c, uint32_t n) {
    (void)c;
    fprintf(stderr, "[rt] swi %u\n", n);
}
void rt_unimpl(const char *what) {
    fprintf(stderr, "[rt] unimplemented: %s\n", what);
}

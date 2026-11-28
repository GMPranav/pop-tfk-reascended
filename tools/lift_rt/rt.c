/* Test runtime for lifted code: flat 4 MB main RAM at 0x02000000 (no libc). Build: see tools/lift_test.py */
#include "rt.h"
#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif
#define RAM_BASE 0x02000000u
#define RAM_SIZE 0x400000u
EXPORT uint8_t rt_ram[RAM_SIZE];
EXPORT uint8_t rt_itcm[0x8000], rt_dtcm[0x4000], rt_swram[0x8000], rt_pal[0x800], rt_oam[0x800];
EXPORT uint32_t rt_ring[65536], rt_ringpos;     /* last function entries (debug: where is the game spinning) */
EXPORT void (*rt_ovr[0x102000])(Cpu *);
EXPORT uint8_t rt_vram[0x800000];
EXPORT uint32_t rt_fault, rt_fault_addr, rt_unimpl_hit, rt_calls, rt_stop;
EXPORT uint32_t rt_cpsr_ctl = 0x1f;
/* hardware registers (0x04000000..) and anything unmapped go to the host: write?, size (1/2/4), address, value -> value */
typedef uint32_t (*RtIo)(uint32_t wr, uint32_t size, uint32_t addr, uint32_t val);
EXPORT RtIo rt_io;
EXPORT void *rt_jb[5];

static uint8_t *p8(uint32_t a) {
    if (a < 0x02000000u) return rt_itcm + (a & 0x7fff);                           /* itcm mirrors through 0x01ffffff */
    if (a - 0x027c0000u < 0x4000) return rt_dtcm + (a - 0x027c0000u);
    if (a - RAM_BASE < 0x1000000u) return rt_ram + (a & (RAM_SIZE - 1));     /* 4 MB mirrored through 0x02ffffff */
    if (a - 0x03000000u < 0x1000000) return rt_swram + (a & 0x7fff);
    if (a - 0x05000000u < 0x1000000) return rt_pal + (a & 0x7ff);
    if (a - 0x06000000u < 0x800000) return rt_vram + (a - 0x06000000u);
    if (a - 0x07000000u < 0x1000000) return rt_oam + (a & 0x7ff);
    return 0;
}
static uint32_t io(uint32_t wr, uint32_t size, uint32_t a, uint32_t v) {
    uint32_t r;
    if (!rt_io) { rt_fault++; rt_fault_addr = a; return 0; }
    r = rt_io(wr, size, a, v);
    if (rt_stop) __builtin_longjmp(rt_jb, 1);
    return r;
}
uint32_t rt_rd8(uint32_t a) { uint8_t *p = p8(a); return p ? *p : io(0, 1, a, 0); }
uint32_t rt_rd16(uint32_t a) { uint8_t *p = p8(a & ~1u); return p ? (uint32_t)(p[0] | (p[1] << 8)) : io(0, 2, a & ~1u, 0); }
uint32_t rt_rd32(uint32_t a) { uint8_t *p = p8(a & ~3u); return p ? (p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)) : io(0, 4, a & ~3u, 0); }
void rt_wr8(uint32_t a, uint32_t v) { uint8_t *p = p8(a); if (p) *p = (uint8_t)v; else io(1, 1, a, v); }
void rt_wr16(uint32_t a, uint32_t v) { uint8_t *p = p8(a & ~1u); if (p) { p[0] = v; p[1] = v >> 8; } else io(1, 2, a & ~1u, v); }
void rt_wr32(uint32_t a, uint32_t v) { uint8_t *p = p8(a & ~3u); if (p) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; } else io(1, 4, a & ~3u, v); }
void rt_unimpl(const char *w) { (void)w; rt_unimpl_hit++; }
void rt_swi(Cpu *c, uint32_t n) { (void)c; io(1, 0xff, 0xffff0000u + n, 0); }

void rt_call(Cpu *c, uint32_t addr) {
    uint32_t lo = 0, hi = rt_table_len;
    addr &= ~1u;
    rt_calls++;
    while (lo < hi) {
        uint32_t m = (lo + hi) / 2;
        if (rt_table[m].addr == addr) { rt_table[m].fn(c); return; }
        if (rt_table[m].addr < addr) lo = m + 1; else hi = m;
    }
    rt_fault++; rt_fault_addr = addr;
}
void rt_jump3(Cpu *c, uint32_t lr0, uint32_t addr) {
    if (addr == lr0 || addr == 0) return;
    rt_call(c, addr);
}

EXPORT void rt_run(uint32_t addr, uint32_t *regs, uint32_t *flags) {
    Cpu c;
    for (int i = 0; i < 16; i++) c.r[i] = regs[i];
    c.n = flags[0]; c.z = flags[1]; c.c = flags[2]; c.v = flags[3];
    if (__builtin_setjmp(rt_jb) == 0) rt_call(&c, addr);
    for (int i = 0; i < 16; i++) regs[i] = c.r[i];
    flags[0] = c.n; flags[1] = c.z; flags[2] = c.c; flags[3] = c.v;
}

/* host access helpers (replacement layer) */
EXPORT void rt_host_write(uint32_t dst, const uint8_t *src, uint32_t n) { for (uint32_t i = 0; i < n; i++) rt_wr8(dst + i, src[i]); }
EXPORT void rt_host_read(uint32_t src, uint8_t *dst, uint32_t n) { for (uint32_t i = 0; i < n; i++) dst[i] = (uint8_t)rt_rd8(src + i); }
EXPORT void rt_host_call(Cpu *c, uint32_t addr) { rt_call(c, addr); }
EXPORT uint32_t rt_host_rd32(uint32_t a) { return rt_rd32(a); }

/* DS BIOS calls. The game reaches them through tiny Thumb wrappers (`svc #n; bx lr`) at 0x02000800..0x0200084c,
   which are replaced here by host code. Numbers follow GBATEK's "DS BIOS Functions". */
#include "pc.h"
#include "lifted_syms.h"
#include <string.h>
#include <stdint.h>
#include <stdlib.h>

static void bios_div(Cpu *c) { /* r0 / r1 -> r0 quotient, r1 remainder, r3 |quotient| */
    int32_t n = (int32_t)c->r[0], d = (int32_t)c->r[1], q, r;
    if (d == 0) {
        q = n < 0 ? -1 : 1;
        r = n;
    } else if (n == INT32_MIN && d == -1) {
        q = INT32_MIN;
        r = 0;
    } else {
        q = n / d;
        r = n % d;
    }
    c->r[0] = (uint32_t)q;
    c->r[1] = (uint32_t)r;
    c->r[3] = (uint32_t)(q < 0 ? -q : q);
}
static void bios_divrem(Cpu *c) {
    bios_div(c);
    c->r[0] = c->r[1];
} /* wrapper that returns the remainder in r0 */

static void bios_cpuset(Cpu *c) { /* r0 src, r1 dst, r2 = count | 1<<24 fill | 1<<26 32-bit */
    uint32_t src = c->r[0], dst = c->r[1], cnt = c->r[2] & 0x1fffff, fill = (c->r[2] >> 24) & 1, w32 = (c->r[2] >> 26) & 1;
    uint32_t step = w32 ? 4 : 2, v = 0;
    if (fill)
        v = w32 ? rt_rd32(src) : rt_rd16(src);
    for (uint32_t i = 0; i < cnt; i++) {
        if (!fill)
            v = w32 ? rt_rd32(src + i * step) : rt_rd16(src + i * step);
        if (w32)
            rt_wr32(dst + i * step, v);
        else
            rt_wr16(dst + i * step, v);
    }
}
static void bios_nop(Cpu *c) {
    (void)c;
}
static void bios_intrwait(Cpu *c) {
    pc_wait_irq(c, c->r[1]);
}
static void bios_vblankwait(Cpu *c) {
    if (pc_env->trace_vw && pc_frame > (unsigned)atoi(pc_env->trace_vw)) {
        static int n;
        if (n++ < 60)
            fprintf(stderr, "[vw] f%u lr %08x\n", pc_frame, c->r[14]);
    }
    pc_wait_irq(c, 1);
}
static void bios_halt(Cpu *c) {
    pc_wait_irq(c, 0xffffffffu);
}
static void bios_reset(Cpu *c) {
    (void)c;
    fputs("[bios] SoftReset requested\n", stderr);
    exit(0);
}

void hle_init_bios(void) {
    hle_register(SYM_func_02000800, bios_reset);
    hle_register(SYM_func_02000804, bios_nop); /* WaitByLoop */
    hle_register(SYM_func_02000808, bios_intrwait);
    hle_register(SYM_func_02000810, bios_vblankwait);
    hle_register(SYM_func_02000814, bios_halt);
    hle_register(SYM_func_02000818, bios_div);
    hle_register(SYM_func_0200081c, bios_divrem);
    hle_register(SYM_func_02000822, bios_cpuset);
}

/* Hardware registers: everything the game touches outside RAM / TCM / VRAM / palette / OAM lands here.
   Unknown registers just remember what was written to them; the interesting ones get real behaviour in their own
   module (os, input, gfx, ...) and are dispatched from here. */
#include "pc.h"
#include "pc_input.h"
#include <stdlib.h>
#include <stdint.h>

static uint32_t regs[0x4000]; /* 0x04000000..0x0400ffff, word granular shadow */
static uint32_t seen[64];

/* Timers 0-3 (0x04000100 + 4n: counter/reload, control). Time is emulated: one frame = 560190 bus cycles (33.51 MHz / 59.83 Hz) from the
   frame counter, plus a little per timer read so busy-wait loops on the tick make progress. Counters are computed on demand from the
   start time; overflow interrupts are raised once per frame tick (pc_timers_frame). */
#define CYCLES_PER_FRAME 560190ull
static uint64_t cycle_extra;
uint64_t pc_now_cycles(void);
static uint64_t cycles_per_frame = CYCLES_PER_FRAME;
static uint64_t now_cycles(void) {
    static int init;
    if (!init) {
        init = 1;
        if (pc_env->timescale)
            cycles_per_frame = CYCLES_PER_FRAME * (uint64_t)atoi(pc_env->timescale);
    }
    return (uint64_t)pc_frame * cycles_per_frame + cycle_extra;
}
static struct {
    uint16_t reload, ctrl;
    uint64_t start;
    uint64_t irq_checked;
} tmr[4];
static const uint32_t tmr_div[4] = {1, 64, 256, 1024};
static uint64_t tmr_ticks(int n);
static uint64_t tmr_overflows(int n) { /* overflows since the timer was started */
    uint64_t period = 0x10000u - tmr[n].reload;
    return tmr_ticks(n) / (period ? period : 0x10000);
}
static uint64_t tmr_ticks(int n) { /* counter increments since start */
    if (!(tmr[n].ctrl & 0x80))
        return 0;
    if ((tmr[n].ctrl & 4) && n > 0)
        return tmr_overflows(n - 1);
    return (now_cycles() - tmr[n].start) / tmr_div[tmr[n].ctrl & 3];
}
static uint32_t tmr_counter(int n) {
    if (!(tmr[n].ctrl & 0x80))
        return tmr[n].reload;
    uint64_t period = 0x10000u - tmr[n].reload;
    return (uint32_t)(tmr[n].reload + tmr_ticks(n) % (period ? period : 0x10000));
}
static void tmr_write(uint32_t a, uint32_t size, uint32_t v) {
    if (pc_env->trace_tmr)
        fprintf(stderr, "[tmr] write %08x size %u <- %08x (frame %u)\n", a, size, v, pc_frame);
    int n = (a - 0x04000100) >> 2, hi = (a & 2);
    if (size == 4) {
        tmr[n].reload = (uint16_t)v;
        v >>= 16;
        hi = 1;
    } else if (!hi) {
        tmr[n].reload = (uint16_t)v;
        return;
    }
    if (hi) {
        uint16_t old = tmr[n].ctrl;
        tmr[n].ctrl = (uint16_t)v;
        if (!(old & 0x80) && (v & 0x80)) {
            tmr[n].start = now_cycles();
            tmr[n].irq_checked = 0;
        }
    }
}
uint64_t pc_now_cycles(void) {
    return now_cycles();
}
void pc_arm7_tick(void);
void pc_timers_frame(void) {
    pc_arm7_tick(); /* once per frame: raise timer overflow interrupts */
    for (int n = 0; n < 4; n++) {
        if (!(tmr[n].ctrl & 0x80) || !(tmr[n].ctrl & 0x40))
            continue;
        uint64_t o = tmr_overflows(n);
        if (o != tmr[n].irq_checked) {
            tmr[n].irq_checked = o;
            if (pc_env->trace_tmr)
                fprintf(stderr, "[tmr] timer %d overflow irq (frame %u, overflows %llu)\n", n, pc_frame, (unsigned long long)o);
            pc_irq_post(1u << (3 + n));
        }
    }
}

/* Hardware divider (0x04000280..) and square-root unit (0x040002b0..): results are computed when an operand is written. */
static void math_update(void) {
    uint32_t cnt = regs[0x280 >> 2];
    int mode = cnt & 3;
    int64_t num = (int64_t)(((uint64_t)regs[0x294 >> 2] << 32) | regs[0x290 >> 2]);
    int64_t den = (int64_t)(((uint64_t)regs[0x29c >> 2] << 32) | regs[0x298 >> 2]);
    if (mode == 0) {
        num = (int32_t)(uint32_t)num;
        den = (int32_t)(uint32_t)den;
    } else if (mode == 1) {
        den = (int32_t)(uint32_t)den;
    }
    int64_t q, r;
    if (den == 0) {
        q = num < 0 ? 1 : -1;
        r = num;
        if (mode == 0)
            q = (int32_t)q;
    } else if (num == INT64_MIN && den == -1) {
        q = INT64_MIN;
        r = 0;
    } else {
        q = num / den;
        r = num % den;
    }
    {
        static int n;
        if (pc_env->trace_math && n++ < 400)
            fprintf(stderr, "[div] frame %u mode %d %lld / %lld = %lld rem %lld\n", pc_frame, mode, (long long)num, (long long)den,
                    (long long)q, (long long)r);
    }
    regs[0x2a0 >> 2] = (uint32_t)q;
    regs[0x2a4 >> 2] = (uint32_t)((uint64_t)q >> 32);
    regs[0x2a8 >> 2] = (uint32_t)r;
    regs[0x2ac >> 2] = (uint32_t)((uint64_t)r >> 32);
    regs[0x280 >> 2] = (cnt & 3) | (den == 0 ? 0x4000 : 0); /* busy bit 15 never set: the result is ready at once */
    uint32_t scnt = regs[0x2b0 >> 2];
    uint64_t param = ((uint64_t)regs[0x2bc >> 2] << 32) | regs[0x2b8 >> 2];
    if (!(scnt & 1))
        param &= 0xffffffffu;
    uint64_t root = 0;
    for (int bit = 31; bit >= 0; bit--) {
        uint64_t t = root | (1ull << bit);
        if (t * t <= param)
            root = t;
    }
    regs[0x2b4 >> 2] = (uint32_t)root;
    regs[0x2b0 >> 2] = scnt & 1;
}

/* DMA channels 0-3 at 0x040000b0 + 12*n: SAD, DAD, CNT (count in the low 21 bits, control in the high half). Transfers run
   when the enable bit is written; a finished channel clears its enable bit so wait loops end. */
static void dma_run(int n) {
    uint32_t *r = &regs[(0xb0 + 12 * n) >> 2];
    uint32_t src = r[0], dst = r[1], cnt = r[2] & 0x1fffff, ctl = r[2] >> 16;
    uint32_t w32 = (ctl >> 10) & 1, dstc = (ctl >> 5) & 3, srcc = (ctl >> 7) & 3, timing = (ctl >> 12) & 7;
    if (!cnt)
        cnt = n == 3 ? 0x200000 : 0x10000;
    if (timing != 0)
        fprintf(stderr, "[dma%d] start timing %u treated as immediate (dst %08x)\n", n, timing, dst);
    int step = w32 ? 4 : 2;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t v = w32 ? rt_rd32(src) : rt_rd16(src);
        if (w32)
            rt_wr32(dst, v);
        else
            rt_wr16(dst, v);
        src += srcc == 1 ? -step : srcc == 2 ? 0 : step;
        dst += dstc == 1 ? -step : dstc == 2 ? 0 : step;
    }
    r[2] &= ~0x80000000u;
}

uint32_t pc_io(uint32_t wr, uint32_t size, uint32_t a, uint32_t v) {
    if (a - 0x04000000u < 0x10000u) {
        uint32_t *r = &regs[(a & 0xffff) >> 2];
        if (a == 0x04000180 && !wr) { /* IPCSYNC: the ARM7 peer's 4 bit value must keep changing (SDK start-up handshake) */
            static uint32_t n;
            return ++n & 1 ? 0 : 1;
        }
        if (a >= 0x04000100 && a < 0x04000110) { /* timers */
            if (wr) {
                tmr_write(a, size, v);
                return 0;
            }
            int n = (a - 0x04000100) >> 2;
            cycle_extra += 300;
            return (a & 2) ? tmr[n].ctrl : tmr_counter(n);
        }
        if (a == 0x04000130 && !wr)
            return pc_input_keyinput();
        if (a == 0x04000136 && !wr)
            return pc_input_extkeyin();
        if (a == 0x04000184 && !wr)
            return (*r & 0x8c04) | 1 | (pc_ipc_recv_empty() ? 0x100 : 0); /* IPCFIFOCNT: send fifo always empty */
        if (a == 0x04000188 && wr) {
            pc_ipc_send(v);
            return 0;
        } /* IPCFIFOSEND */
        if (a >= 0x04000400 && a < 0x04000600) { /* geometry engine: command FIFO / command ports (gx.c) */
            if (wr) {
                pc_gx_write(a, v);
                return 0;
            }
        }
        if (a == 0x04000600 && !wr)
            return pc_gx_status();
        if (a >= 0x04000620 && a < 0x040006a4 && !wr)
            return pc_gx_read(a);
        if ((a == 0x04000208 || a == 0x04000210 || a == 0x04000214) && !wr && (rt_cpsr_ctl & 0x1f) == 0x12 && pc_env->trace_irqreg)
            fprintf(stderr, "[irqreg] read %08x = %08x (frame %u)\n", a, regs[(a & 0xffff) >> 2], pc_frame);
        if (a == 0x04000214 && wr) {
            __atomic_fetch_and(r, ~v, __ATOMIC_SEQ_CST); /* the clock thread sets bits meanwhile */
            return 0;
        } /* IF: write 1 to acknowledge */
        if (wr) {
            if (size == 4)
                *r = v;
            else if (size == 2)
                *r = (*r & ~(0xffffu << ((a & 2) * 8))) | ((v & 0xffff) << ((a & 2) * 8));
            else
                *r = (*r & ~(0xffu << ((a & 3) * 8))) | ((v & 0xff) << ((a & 3) * 8));
            if (a >= 0x04000280 && a < 0x040002c0)
                math_update();
            if (a >= 0x04000240 && a < 0x0400024a) { /* VRAMCNT_A..I: remap the video banks */
                for (int k = 0; k < 10; k++)
                    pc_vramcnt[k] = (uint8_t)(regs[(0x240 + k) >> 2] >> (8 * ((0x240 + k) & 3)));
                pc_vram_remap();
            }
            if (a >= 0x040000b0 && a < 0x040000e0) {
                int n = (a - 0x040000b0) / 12, off = (a - 0x040000b0) % 12;
                if (off >= 8 && (regs[(0xb0 + 12 * n + 8) >> 2] & 0x80000000u))
                    dma_run(n);
            }
            return 0;
        }
        return *r >> ((a & 3) * 8);
    }
    if (a == 0x04100000 && !wr)
        return pc_ipc_recv_pop();               /* IPCFIFORECV */
    if (a >= 0x0a010000u && pc_env->trap_bad) { /* wild pointer: dump the last functions entered and stop (debug) */
        fprintf(stderr, "[trap] %s%u at %08x; last functions:", wr ? "W" : "R", size, a);
        for (int k = 60; k > 0; k--)
            fprintf(stderr, " %08x", rt_ring[(rt_ringpos - k) & 65535]);
        fprintf(stderr, "\n[trap] registers:");
        Cpu *cpu = pc_current_cpu();
        for (int k = 0; cpu && k < 16; k++)
            fprintf(stderr, " r%d=%08x", k, cpu->r[k]);
        fprintf(stderr, "\n");
        if (pc_env->dump) { /* PC_DUMP=hexaddr: 0x100 bytes of guest memory at the trap */
            uint32_t d = (uint32_t)strtoul(pc_env->dump, 0, 16);
            for (uint32_t k = 0; k < 0x100; k += 16)
                fprintf(stderr, "[dump] %08x: %08x %08x %08x %08x\n", d + k, rt_rd32(d + k), rt_rd32(d + k + 4), rt_rd32(d + k + 8),
                        rt_rd32(d + k + 12));
        }
        if (pc_env->dumpfile) { /* PC_DUMPFILE=path PC_DUMP=addr PC_DUMPLEN=hex: raw guest memory to a file */
            uint32_t d = pc_env->dump ? (uint32_t)strtoul(pc_env->dump, 0, 16) : 0x02000000u;
            uint32_t n = pc_env->dumplen ? (uint32_t)strtoul(pc_env->dumplen, 0, 16) : 0x1000;
            FILE *f = fopen(pc_env->dumpfile, "wb");
            for (uint32_t k = 0; f && k < n; k++)
                fputc((int)rt_rd8(d + k), f);
            if (f)
                fclose(f);
        }
        exit(2);
    }
    uint32_t h = (a >> 4) & 63;
    if (seen[h] != a) {
        seen[h] = a;
        fprintf(stderr, "[io] %s%u %08x%s\n", wr ? "W" : "R", size, a, wr ? "" : " (returns 0)");
    }
    return 0;
}

uint32_t pc_irq_ime(void) {
    return regs[0x208 >> 2] & 1;
}
uint32_t pc_irq_ie(void) {
    return regs[0x210 >> 2];
}
uint32_t *pc_irq_if(void) {
    return &regs[0x214 >> 2];
}

uint32_t pc_io_reg32(uint32_t addr) {
    return regs[(addr & 0xffff) >> 2];
}
void pc_io_set32(uint32_t addr, uint32_t v) {
    regs[(addr & 0xffff) >> 2] = v;
}

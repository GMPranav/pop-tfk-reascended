/* Guest memory map of the Nintendo DS (ARM9 view) for the lifted game. */
#include "rt.h"
#include "pc.h"
#include "pc_layout.h"
#include <stdlib.h>

uint8_t pc_ram[PC_RAM_SIZE];
uint8_t *pc_itcm_image, *pc_dtcm_image;
uint32_t pc_itcm_image_size, pc_dtcm_image_size;
uint8_t pc_itcm[0x8000], pc_dtcm[0x4000], pc_swram[0x8000], pc_pal[0x800], pc_oam[0x800];

static inline uint8_t *p8(uint32_t a) {
    if (a < 0x02000000u)
        return pc_itcm + (a & 0x7fff); /* itcm mirrors through 0x01ffffff */
    if (a - 0x027c0000u < 0x4000)
        return pc_dtcm + (a - 0x027c0000u);
    if (a - 0x02000000u < 0x1000000u)
        return pc_ram + (a & (PC_RAM_SIZE - 1)); /* 4 MB mirrored through 0x02ffffff */
    if (a - 0x03000000u < 0x1000000u)
        return pc_swram + (a & 0x7fff);
    if (a - 0x05000000u < 0x1000000u)
        return pc_pal + (a & 0x7ff);
    if (a - 0x06000000u < 0x900000u)
        return pc_vram_ptr(a);
    if (a - 0x07000000u < 0x1000000u)
        return pc_oam + (a & 0x7ff);
    return 0;
}
uint32_t rt_rd8(uint32_t a) {
    uint8_t *p = p8(a);
    return p ? *p : pc_io(0, 1, a, 0);
}
uint32_t rt_rd16(uint32_t a) {
    if (pc_rwatch_len && a - pc_rwatch_lo < pc_rwatch_len &&
        pc_env->watchr16) { /* PC_WATCHR16=1: the read watch also covers 16-bit reads (logged like the 32-bit ones) */
        static int logged16 = -1;
        static uint32_t from16 = 0xffffffffu;
        if (logged16 < 0)
            logged16 = pc_env->watchr_log ? atoi(pc_env->watchr_log) : 0;
        if (from16 == 0xffffffffu)
            from16 = pc_env->watchr_from ? (uint32_t)atoi(pc_env->watchr_from) : 0;
        if (logged16 > 0 && pc_frame >= from16) {
            logged16--;
            fprintf(stderr, "[rwatch16] f%u %08x recent:", pc_frame, a);
            for (int k = 40; k > 0; k--)
                fprintf(stderr, " %08x", rt_ring[(rt_ringpos - k) & 65535]);
            fputc('\n', stderr);
        }
    }
    if (pc_irq_flag)
        pc_irq_poll();
    uint8_t *p = p8(a & ~1u);
    return p ? (uint32_t)(p[0] | (p[1] << 8)) : pc_io(0, 2, a & ~1u, 0);
}
uint32_t pc_det_period, pc_det_count; /* PC_DET=n: deterministic time - one VBlank every n 32-bit guest loads instead of the wall clock */
uint32_t pc_rwatch_lo, pc_rwatch_len; /* PC_WATCHR=addr,len: count 32-bit reads of a range (printed at exit by main) */
uint32_t pc_rwatch_count[256];
/* PC_RENDER_ALL=1 (headless deterministic runs): the 2D / 3D compositor runs at every VBlank, as in the window, so that capture (PC_CAPTURE) sees every sprite frame */
static int pc_render_all(void) {
    static int on = -1;
    if (on < 0)
        on = pc_env->render_all != 0;
    return on;
}
/* a read for the host's own use (the renderer): unlike a guest load it does not advance deterministic time or deliver interrupts */
uint32_t pc_peek32(uint32_t a) {
    uint8_t *p = p8(a & ~3u);
    return p ? (p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)) : 0;
}
uint32_t rt_rd32(uint32_t a) {
    if (pc_rwatch_len && a - pc_rwatch_lo < pc_rwatch_len) {
        pc_rwatch_count[((a - pc_rwatch_lo) >> 2) & 255]++;
        static int logged = -1; /* PC_WATCHR_LOG=n: also print who read it (the last function entries), first n reads */
        if (logged < 0)
            logged = pc_env->watchr_log ? atoi(pc_env->watchr_log) : 0;
        static uint32_t from = 0xffffffffu;
        if (from == 0xffffffffu)
            from = pc_env->watchr_from ? (uint32_t)atoi(pc_env->watchr_from) : 0;
        if (logged > 0 && pc_frame >= from) {
            logged--;
            fprintf(stderr, "[rwatch] f%u %08x recent:", pc_frame, a);
            for (int k = 6; k > 0; k--)
                fprintf(stderr, " %08x", rt_ring[(rt_ringpos - k) & 65535]);
            fputc('\n', stderr);
        }
    }
    if (pc_det_period && ++pc_det_count >= pc_det_period) {
        pc_det_count = 0;
        pc_frame++;
        pc_irq_post(1);
        if (pc_render_all()) {
            static uint32_t up[PC_FRAME_MAX_W * 192 * 4], lo[PC_FRAME_MAX_W * 192 * 4];
            PcFrameInfo fi;
            pc_gfx_render_frame(up, lo, &fi);
        }
        pc_det_vblank();
    }
    if (pc_irq_flag)
        pc_irq_poll();
    uint8_t *p = p8(a & ~3u);
    return p ? (p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)) : pc_io(0, 4, a & ~3u, 0);
}
static void watch_range_w(uint32_t a, uint32_t v);
void rt_wr8(uint32_t a, uint32_t v) {
    watch_range_w(a, v);
    uint8_t *p = p8(a);
    if (p)
        *p = (uint8_t)v;
    else
        pc_io(1, 1, a, v);
}
void rt_wr16(uint32_t a, uint32_t v) {
    watch_range_w(a, v);
    if (pc_watch && (a & ~3u) == pc_watch) {
        fprintf(stderr, "[watch16] %08x <- %04x, recent:", a, v);
        for (int k = 10; k > 0; k--)
            fprintf(stderr, " %08x", rt_ring[(rt_ringpos - k) & 65535]);
        fputc('\n', stderr);
    }
    uint8_t *p = p8(a & ~1u);
    if (p) {
        p[0] = v;
        p[1] = v >> 8;
    } else
        pc_io(1, 2, a & ~1u, v);
}
uint32_t pc_watch; /* PC_WATCH=hexaddr: report every 32-bit write to that word (debug) */
/* PC_WATCHW=lo,len (hex): the first PC_WATCHW_LOG (default 8) writes into the range from frame PC_WATCHW_FROM on are printed with the last function entries (who fills it) */
static void watch_range_w(uint32_t a, uint32_t v) {
    static uint32_t lo = 1, len, left = 8, from;
    static int init;
    if (!init) {
        init = 1;
        const char *e = pc_env->watchw;
        if (e) {
            char *end;
            lo = (uint32_t)strtoul(e, &end, 16);
            len = *end == ',' ? (uint32_t)strtoul(end + 1, 0, 16) : 0x100;
        } else
            len = 0;
        if (pc_env->watchw_log)
            left = (uint32_t)atoi(pc_env->watchw_log);
        if (pc_env->watchw_from)
            from = (uint32_t)atoi(pc_env->watchw_from);
    }
    if (!len || a - lo >= len || !left || pc_frame < from || (v == 0 && pc_env->watchw_nz))
        return;
    left--;
    fprintf(stderr, "[wwatch] f%u %08x <- %08x recent:", pc_frame, a, v);
    for (int k = 40; k > 0; k--)
        fprintf(stderr, " %08x", rt_ring[(rt_ringpos - k) & 65535]);
    fputc('\n', stderr);
}
void rt_wr32(uint32_t a, uint32_t v) {
    watch_range_w(a, v);
    if (pc_watch && (a & ~3u) == pc_watch) {
        fprintf(stderr, "[watch] %08x <- %08x, recent:", a, v);
        for (int k = 60; k > 0; k--)
            fprintf(stderr, " %08x", rt_ring[(rt_ringpos - k) & 65535]);
        fputc('\n', stderr);
    }
    uint8_t *p = p8(a & ~3u);
    if (p) {
        p[0] = v;
        p[1] = v >> 8;
        p[2] = v >> 16;
        p[3] = v >> 24;
    } else
        pc_io(1, 4, a & ~3u, v);
}
void pc_mem_write(uint32_t dst, const void *src, uint32_t n) {
    for (uint32_t i = 0; i < n; i++)
        rt_wr8(dst + i, ((const uint8_t *)src)[i]);
}
void pc_mem_read(uint32_t src, void *dst, uint32_t n) {
    for (uint32_t i = 0; i < n; i++)
        ((uint8_t *)dst)[i] = (uint8_t)rt_rd8(src + i);
}

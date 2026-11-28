/* DS video memory: nine VRAM banks (A-I) that the game maps onto the BG / OBJ / LCDC / texture address ranges with the VRAMCNT
   registers (0x04000240..0x04000249). Every bank keeps its own storage; the address windows are rebuilt from VRAMCNT whenever
   it is written. Window granularity is 16 KB. Overlapping mappings use the first bank (hardware ORs them; the game does not rely on it). */
#include "pc.h"
#include <string.h>

typedef struct {
    uint8_t *mem;
    uint32_t size;
} Bank;
static uint8_t bank_a[0x20000], bank_b[0x20000], bank_c[0x20000], bank_d[0x20000], bank_e[0x10000], bank_f[0x4000], bank_g[0x4000],
    bank_h[0x8000], bank_i[0x4000];
static const Bank banks[9] = {{bank_a, 0x20000}, {bank_b, 0x20000}, {bank_c, 0x20000}, {bank_d, 0x20000}, {bank_e, 0x10000},
                              {bank_f, 0x4000},  {bank_g, 0x4000},  {bank_h, 0x8000},  {bank_i, 0x4000}};
static const uint32_t lcdc_base[9] = {0x06800000, 0x06820000, 0x06840000, 0x06860000, 0x06880000,
                                      0x06890000, 0x06894000, 0x06898000, 0x068A0000};

static uint8_t *win_bga[32], *win_obja[16], *win_bgb[8], *win_objb[8]; /* 16 KB windows */
static uint8_t junk[0x4000];
uint8_t pc_vramcnt[10];                          /* A B C D E F G (WRAMCNT slot unused) H I */
uint8_t *pc_texture_bank[4], *pc_texpal_bank[6]; /* kept for a future 3D renderer */

static void map_range(uint8_t **win, int nwin, uint32_t offset, const Bank *b) {
    for (uint32_t o = 0; o < b->size; o += 0x4000) {
        uint32_t slot = (offset + o) / 0x4000;
        if (slot < (uint32_t)nwin && !win[slot])
            win[slot] = b->mem + o;
    }
}

void pc_vram_remap(void) {
    memset(win_bga, 0, sizeof win_bga);
    memset(win_obja, 0, sizeof win_obja);
    memset(win_bgb, 0, sizeof win_bgb);
    memset(win_objb, 0, sizeof win_objb);
    memset(pc_texture_bank, 0, sizeof pc_texture_bank);
    memset(pc_texpal_bank, 0, sizeof pc_texpal_bank);
    for (int i = 0; i < 9; i++) {
        uint8_t cnt = pc_vramcnt[i < 7 ? i : i + 1];
        if (!(cnt & 0x80))
            continue;
        uint32_t mst = cnt & 7, off = (cnt >> 3) & 3;
        const Bank *b = &banks[i];
        switch (i) {
            case 0:
            case 1: /* A, B: 128 KB */
                if (mst == 1)
                    map_range(win_bga, 32, 0x20000 * off, b);
                else if (mst == 2)
                    map_range(win_obja, 16, 0x20000 * (off & 1), b);
                else if (mst == 3)
                    pc_texture_bank[off] = b->mem;
                break;
            case 2: /* C */
                if (mst == 1)
                    map_range(win_bga, 32, 0x20000 * off, b);
                else if (mst == 3)
                    pc_texture_bank[off] = b->mem;
                else if (mst == 4)
                    map_range(win_bgb, 8, 0, b);
                break;
            case 3: /* D */
                if (mst == 1)
                    map_range(win_bga, 32, 0x20000 * off, b);
                else if (mst == 3)
                    pc_texture_bank[off] = b->mem;
                else if (mst == 4)
                    map_range(win_objb, 8, 0, b);
                break;
            case 4: /* E: 64 KB */
                if (mst == 1)
                    map_range(win_bga, 32, 0, b);
                else if (mst == 2)
                    map_range(win_obja, 16, 0, b);
                else if (mst == 3)
                    pc_texpal_bank[0] = b->mem;
                break;
            case 5:
            case 6: { /* F, G: 16 KB */
                uint32_t o = 0x4000 * (off & 1) + 0x10000 * (off >> 1);
                if (mst == 1)
                    map_range(win_bga, 32, o, b);
                else if (mst == 2)
                    map_range(win_obja, 16, o, b);
                else if (mst == 3)
                    pc_texpal_bank[1 + (off & 3) % 4] = b->mem;
                break;
            }
            case 7: /* H: 32 KB */
                if (mst == 1)
                    map_range(win_bgb, 8, 0, b);
                break;
            case 8: /* I: 16 KB */
                if (mst == 1)
                    map_range(win_bgb, 8, 0x8000, b);
                else if (mst == 2)
                    map_range(win_objb, 8, 0, b);
                break;
        }
    }
}

uint8_t *pc_vram_ptr(uint32_t a) {
    uint32_t off = a & 0x00ffffffu;
    switch ((a >> 20) & 0xf) {
        case 0x0:
        case 0x1: {
            uint8_t *w = win_bga[(off & 0x7ffff) >> 14];
            return (w ? w : junk) + (a & 0x3fff);
        }
        case 0x2:
        case 0x3: {
            uint8_t *w = win_bgb[(off & 0x1ffff) >> 14];
            return (w ? w : junk) + (a & 0x3fff);
        }
        case 0x4:
        case 0x5: {
            uint8_t *w = win_obja[(off & 0x3ffff) >> 14];
            return (w ? w : junk) + (a & 0x3fff);
        }
        case 0x6:
        case 0x7: {
            uint8_t *w = win_objb[(off & 0x1ffff) >> 14];
            return (w ? w : junk) + (a & 0x3fff);
        }
        default: /* 0x068xxxxx: LCDC view of the banks */
            for (int i = 0; i < 9; i++)
                if (a >= lcdc_base[i] && a < lcdc_base[i] + banks[i].size)
                    return banks[i].mem + (a - lcdc_base[i]);
            return junk + (a & 0x3fff);
    }
}

/* LCDC bank by index 0..3 (A-D) for "VRAM display" mode */
const uint8_t *pc_vram_bank(int i) {
    return banks[i].mem;
}

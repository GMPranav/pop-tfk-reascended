/* Game card (CARD library) replaced by reads from the .nds file. */
#include "pc.h"
#include "lifted_syms.h"
#include <stdlib.h>
#include <string.h>

uint8_t *pc_rom;
uint32_t pc_rom_size;

/* CARDi_ReadRom(dma, src, dst, len, callback, arg): copy ROM bytes, then run the completion callback */
static void card_read_rom(Cpu *c) {
    uint32_t src = c->r[1], dst = c->r[2], n = c->r[3], cb = pc_stackarg(c, 0), arg = pc_stackarg(c, 1);
    if (pc_env->trace_card)
        fprintf(stderr, "[card] read rom %08x len %06x -> %08x%s (base word %08x)\n", src, n, dst, cb ? " (+callback)" : "",
                rt_rd32(0x021385e0));
    if (src < pc_rom_size)
        pc_mem_write(dst, pc_rom + src, src + n <= pc_rom_size ? n : pc_rom_size - src);
    if (cb) {
        c->r[0] = arg;
        rt_call(c, cb);
    }
}
static void card_rom_id(Cpu *c) {
    c->r[0] = 0x00000fc2;
}

void hle_init_card(void) {
    hle_register(SYM_CARDi_ReadRom, card_read_rom);
    hle_register(SYM_CARDi_ReadRomIDCore, card_rom_id);
}

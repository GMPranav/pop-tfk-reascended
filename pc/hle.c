/* Registration of every host replacement of lifted code. Add new modules here. */
#include "pc.h"
#include <string.h>
#include "lifted_syms.h"

static void ret1(Cpu *c) {
    c->r[0] = 1;
}

static void hook_stream_start(Cpu *c) {
    pc_snd_start_bgm(c->r[1]);
    rt_call_original(c, SYM_func_020884b8);
}

/* crt0 clears ITCM/DTCM and then copies their initial contents from "autoload" blocks appended to the image; the extracted arm9.bin does
   not contain those blocks, so after the autoload step (func_02000a6c) put the extracted itcm.bin / dtcm.bin back (IRQ table, tick, ...). */
static void autoload_done(Cpu *c) {
    rt_call_original(c, SYM_func_02000a6c);
    memcpy(pc_itcm, pc_itcm_image, pc_itcm_image_size < sizeof pc_itcm ? pc_itcm_image_size : sizeof pc_itcm);
    memcpy(pc_dtcm, pc_dtcm_image, pc_dtcm_image_size < sizeof pc_dtcm ? pc_dtcm_image_size : sizeof pc_dtcm);
}

void hle_init_all(void) {
    hle_register(SYM_func_02000a6c, autoload_done);
    hle_register(SYM_PXI_IsCallbackReady, ret1); /* the ARM7 is always "ready" */
    hle_register(SYM_func_020884b8, hook_stream_start);
    hle_init_card();
    hle_init_os();
    hle_init_bios();
    hle_init_irq();
    hle_init_debug();
    hle_init_control();
    hle_init_widescreen();
}

/* Platform layer for the lifted game: shared declarations. */
#ifndef PC_H
#define PC_H
#include "rt.h"
#include <stdio.h>
#include <stdlib.h>
#include "pc_env.h"  /* the PC_* debug switches */
#include "pc_diag.h" /* pc_diag(), trace files */

#define PC_RAM_SIZE 0x400000u

/* guest memory (mem.c) */
extern uint8_t pc_ram[PC_RAM_SIZE], pc_itcm[0x8000], pc_dtcm[0x4000], pc_swram[0x8000], pc_pal[0x800], pc_oam[0x800];
void pc_mem_write(uint32_t dst, const void *src, uint32_t n);
void pc_mem_read(uint32_t src, void *dst, uint32_t n);

extern uint32_t pc_watch, pc_det_period, pc_rwatch_lo, pc_rwatch_len, pc_rwatch_count[256];
extern uint32_t rt_calls, rt_fault, rt_ring[65536], rt_ringpos;

/* 2D renderer (gfx2d.c) and SDL window (window.c) */
int pc_window_run(int seconds);
void pc_det_vblank(void);          /* main.c: PC_DET runs call this after every VBlank (screenshots and the stop frame) */
uint32_t pc_peek32(uint32_t addr); /* mem.c: a load without side effects, for the host side */

/* 3D geometry engine (gx.c) */
void pc_gx_write(uint32_t addr, uint32_t value); /* write to the command FIFO (0x04000400) or a command port (0x04000440..) */
/* virtual ARM7 sound engine (sound.c) */
void pc_snd_command(uint32_t id, const uint32_t arg[4]); /* one SNDCommand from the ARM9 library */
void pc_snd_quarter(void);                               /* clock thread, four times per frame: mixes 1/4 frame of audio */
void pc_snd_frame(void);                                 /* once per frame: advances the engine when no audio device drives it */
void pc_snd_audio(int16_t *out, int frames);             /* SDL audio callback: 32768 Hz stereo */
void pc_snd_set_audio(int open);
int pc_snd_rate(void);                      /* mix rate of pc_snd_audio (32768, or 48000 with RemasterAudio) */
void pc_snd_start_fake_device(void);        /* tests: PC_FAKEAUDIO=1 */
const uint32_t *pc_gx_frame_hd(int *scale); /* the same frame at its internal resolution (256*scale x 192*scale) */
int pc_gx_scale(void);
int pc_gx_width(void);              /* width in pixels of the last 3D frame (pc_gx_scale() * 256, or * 342 in the widescreen scene) */
const uint32_t *pc_gx_frame(void);  /* last rendered 3D frame, 256x192 ARGB (alpha 0 = transparent) */
uint32_t pc_gx_status(void);        /* GXSTAT */
uint32_t pc_gx_read(uint32_t addr); /* POS_RESULT / VEC_RESULT / CLIPMTX / VECMTX reads */

/* video memory banks (vram.c) */
extern uint8_t pc_vramcnt[10];
void pc_vram_remap(void);
uint8_t *pc_vram_ptr(uint32_t addr);
const uint8_t *pc_vram_bank(int i);
extern uint8_t *pc_texture_bank[4], *pc_texpal_bank[6]; /* the banks mapped as texture and texture palette memory */
extern uint8_t pc_ui_mask[];                            /* gfx2d.c: per DS pixel of the wide screen, 1 = 2D on top of the 3D scene */
uint32_t pc_io_reg32(uint32_t addr);                    /* shadow of a hardware register (io.c) */
void pc_io_set32(uint32_t addr, uint32_t v);

/* hardware registers and unmapped addresses (io.c) */
uint32_t pc_io(uint32_t write, uint32_t size, uint32_t addr, uint32_t val);

/* replacing lifted functions with host code: hle_register(SYM_OS_CreateThread, fn) (hle.c). fn gets the guest registers:
   arguments in c->r[0..3] / stack at c->r[13], result in c->r[0]. */
typedef void (*HleFn)(Cpu *c);
void pc_trace_functions(const char *list);    /* PC_TRACE_FN debugging aid */
void rt_call_original(Cpu *c, uint32_t addr); /* from a replacement: run the one it covers, or the lifted original */
void hle_register(uint32_t addr, HleFn fn);
void hle_init_all(void);
void hle_init_card(void);
void hle_init_os(void);
void hle_init_bios(void);
void hle_init_irq(void);
void hle_init_debug(void);
void hle_init_control(void);
void hle_init_widescreen(void);

/* virtual ARM7 (arm7.c) */
void pc_ipc_send(uint32_t word);
uint32_t pc_ipc_recv_pop(void);
int pc_ipc_recv_empty(void);

/* interrupts and time (os_irq.c) */
extern uint32_t pc_irq_flag;     /* set when an interrupt may be deliverable; polled at guest loads (use the atomic builtins) */
void pc_irq_post(uint32_t bits); /* from any host thread: set IF bits */
void pc_irq_poll(void);          /* deliver a pending interrupt on the current guest thread */
Cpu *pc_current_cpu(void);
void pc_start_clock(void);
extern int pc_snap_enabled;              /* window mode: the clock thread renders a snapshot at every VBlank */
void pc_wait_irq(Cpu *c, uint32_t mask); /* sleep until the next frame, raise VBlank, run the guest IRQ handler */
void pc_raise_irq(Cpu *c, uint32_t bits);
uint32_t pc_irq_ime(void), pc_irq_ie(void), *pc_irq_if(void);
extern uint32_t rt_cpsr_ctl, pc_frame;
uint64_t pc_now_cycles(void);           /* emulated time in bus cycles (io.c) */
extern volatile uint32_t pc_sub_cycles; /* cycles into the current frame, advanced by the clock thread in quarter frames */
extern volatile double pc_vblank_qpc;   /* host time (ms) of the last VBlank tick */
/* host time spent per part, collected for perf_trace.txt (os_irq.c) */
extern double pc_perf_ea, pc_perf_eb, pc_perf_poly_ms, pc_perf_poly_max, pc_perf_win_ms, pc_perf_win_max;
extern unsigned pc_perf_poly_n, pc_perf_win_n;

void pc_os_save_irq_context(uint32_t ctx, jmp_buf *jb, const Cpu *regs, uint32_t cpsr);
void pc_os_load_context(Cpu *c, uint32_t ctx);

/* input (input.c) */
/* input layer: see pc_input.h */

extern uint8_t *pc_itcm_image, *pc_dtcm_image; /* initial ITCM / DTCM contents (the autoload blocks of the original image) */
extern uint32_t pc_itcm_image_size, pc_dtcm_image_size;

/* overlays (rt_core.c): images are read at start-up, the loaded one is detected from guest RAM */
extern uint8_t *pc_ov_image[4];
extern uint32_t pc_ov_size[4];

/* ROM (card.c) */
extern uint8_t *pc_rom;
extern char pc_game_dir[1024];
extern uint32_t pc_sdat_rom_start, pc_sdat_rom_size;
void pc_snd_start_bgm(uint32_t strm_id);
int pc_capture(void); /* gx.c: PC_CAPTURE / CaptureMisses: write what the neural bake does not cover to data/capture */
void pc_cfg_str(const char *key, char *out, size_t n, const char *def); /* config.ini string value */
int pc_cfg_int(const char *key, int def);                       /* config.ini value (Fullscreen, WindowScale, SmoothScaling, Volume) */
void pc_snd_set_volume(int percent); /* master volume 0..100 */ /* folder holding data/ and saves/ */
int pc_extract_rom(const char *rom_path, const char *game_dir); /* romfs.c: unpack the .nds into <game_dir>/data */
int pc_romfs_load(const char *game_dir);                        /* romfs.c: build the virtual game card from <game_dir>/data */
uint8_t *pc_blz_decompress(const uint8_t *pak, uint32_t pak_len, uint32_t *out_len);
extern uint32_t pc_rom_size;

/* guest threads (os_thread.c) */
void pc_threads_start(uint32_t entry);

/* helpers for host code that reads guest stack arguments */
static inline uint32_t pc_stackarg(Cpu *c, int k) {
    return rt_rd32(c->r[13] + 4 * k);
}
#endif

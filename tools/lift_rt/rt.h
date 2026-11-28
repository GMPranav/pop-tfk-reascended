/* Runtime for lifted ARM9 code (tools/lift.py). */
#ifndef LIFT_RT_H
#define LIFT_RT_H
typedef __UINT8_TYPE__ uint8_t; typedef __INT8_TYPE__ int8_t; typedef __UINT16_TYPE__ uint16_t; typedef __INT16_TYPE__ int16_t;
typedef __UINT32_TYPE__ uint32_t; typedef __INT32_TYPE__ int32_t; typedef __UINT64_TYPE__ uint64_t; typedef __INT64_TYPE__ int64_t;

#ifdef RT_HOSTED
#include <setjmp.h>
#endif
typedef struct Cpu { uint32_t r[16]; uint32_t n, z, c, v; } Cpu;

uint32_t rt_rd8(uint32_t a);  uint32_t rt_rd16(uint32_t a);  uint32_t rt_rd32(uint32_t a);
void rt_wr8(uint32_t a, uint32_t v); void rt_wr16(uint32_t a, uint32_t v); void rt_wr32(uint32_t a, uint32_t v);
void rt_call(Cpu *c, uint32_t addr);          /* call a function by address (bit0 = thumb) */
void rt_jump3(Cpu *c, uint32_t lr0, uint32_t addr);   /* branch to a computed address: our own return address means `return`, otherwise call+return */
void rt_swi(Cpu *c, uint32_t n);
void rt_unimpl(const char *what);
extern uint32_t rt_cpsr_ctl;                  /* cpsr bits 0-7 (mode, I/F/T) */

typedef struct { uint32_t addr; void (*fn)(Cpu *); } RtEntry;
extern const RtEntry rt_table[]; extern const uint32_t rt_table_len;

#define RT_ROR(v, s) ((s) ? (((uint32_t)(v) >> ((s) & 31)) | ((uint32_t)(v) << ((32 - (s)) & 31))) : (uint32_t)(v))
#define RT_RORR(v, s) RT_ROR(v, (s) & 31)
#define RT_LSL(v, s) (((s) & 255) < 32 ? (uint32_t)(v) << ((s) & 255) : 0u)
#define RT_LSR(v, s) (((s) & 255) < 32 ? (uint32_t)(v) >> ((s) & 255) : 0u)
#define RT_ASR(v, s) ((uint32_t)((int32_t)(v) >> (((s) & 255) < 32 ? ((s) & 255) : 31)))
#define RT_LSLC(v, s, cc) (((s) & 255) == 0 ? (uint32_t)(cc) : ((s) & 255) < 32 ? (((uint32_t)(v) >> (32 - ((s) & 255))) & 1) : ((s) & 255) == 32 ? ((uint32_t)(v) & 1) : 0u)
#define RT_LSRC(v, s, cc) (((s) & 255) == 0 ? (uint32_t)(cc) : ((s) & 255) < 32 ? (((uint32_t)(v) >> (((s) & 255) - 1)) & 1) : ((s) & 255) == 32 ? ((uint32_t)(v) >> 31) : 0u)
#define RT_ASRC(v, s, cc) (((s) & 255) == 0 ? (uint32_t)(cc) : ((s) & 255) < 32 ? (((uint32_t)(v) >> (((s) & 255) - 1)) & 1) : ((uint32_t)(v) >> 31))
#define RT_RORC(v, s, cc) (((s) & 255) == 0 ? (uint32_t)(cc) : ((s) & 31) == 0 ? ((uint32_t)(v) >> 31) : (((uint32_t)(v) >> (((s) & 31) - 1)) & 1))
#define RT_CLZ(v) ((v) ? (uint32_t)__builtin_clz(v) : 32u)
extern uint32_t rt_ring[65536], rt_ringpos;
extern void (*rt_ovr[0x102000])(Cpu *);      /* host overrides, indexed by (addr - 0x01ff8000) / 4 (SDK / hardware replacement layer) */
#define RT_ENTER(a) do { rt_ring[rt_ringpos++ & 65535] = (a); if (rt_ovr[((a) - 0x01ff8000u) >> 2]) { rt_ovr[((a) - 0x01ff8000u) >> 2](c); return; } } while (0)
#ifdef RT_HOSTED
/* OS_SaveContext is setjmp-like (returns twice); inline it into the caller so the host can longjmp back to it */
void rt_save_context(Cpu *c, jmp_buf *jb);
void rt_after_resume(Cpu *c);
#define RT_SAVE_CONTEXT(c) do { jmp_buf jb_; if (setjmp(jb_) == 0) rt_save_context(c, &jb_); else rt_after_resume(c); } while (0)
#else
#define RT_SAVE_CONTEXT(c) OS_SaveContext(c)
#endif
#define RT_ENTER_OV(a) (rt_ring[rt_ringpos++ & 65535] = (a))      /* overlay code: trace only (addresses are shared between overlays) */
#define RT_UNIMPL(w) rt_unimpl(w)
/* the generated function tables of the four overlays (lift.py) */
extern const RtEntry rt_table_ov000[], rt_table_ov001[], rt_table_ov002[], rt_table_ov003[];
extern const uint32_t rt_table_ov000_len, rt_table_ov001_len, rt_table_ov002_len, rt_table_ov003_len;

#endif

/* Guest threads on host threads.
   The SDK scheduler (lists, priorities, mutexes, message queues) stays lifted code; only the context switch is host code:
   OS_SaveContext is expanded into its caller as setjmp (RT_SAVE_CONTEXT), OS_LoadContext hands the baton to the host thread
   that owns the target context (or starts a new one for a context made by OS_InitContext) and parks the caller. Only one
   host thread runs guest code at any time. */
#include "pc.h"
#include "lifted_syms.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct HostThread HostThread;
struct HostThread {
    pthread_t th;
    pthread_cond_t cv;
    int go;               /* baton: set by whoever switches to this thread */
    Cpu cpu;              /* guest registers of this thread */
    uint32_t start_ctx;   /* for a thread that has not run yet: the OSContext to start from */
    struct Saved *resume; /* set by the switcher: the saved context this thread must continue from */
};

typedef struct Saved Saved;
struct Saved {
    uint32_t ctx;
    HostThread *owner;
    jmp_buf *jb;
    Cpu regs;
    uint32_t cpsr;
    int valid;
};
#define MAXSAVED 256
static Saved saved[MAXSAVED];
static pthread_mutex_t baton = PTHREAD_MUTEX_INITIALIZER;
static __thread HostThread *self;
static HostThread *main_thread;

static Saved *find(uint32_t ctx) {
    for (int i = 0; i < MAXSAVED; i++)
        if (saved[i].valid && saved[i].ctx == ctx)
            return &saved[i];
    return 0;
}
static Saved *slot(uint32_t ctx) {
    Saved *s = find(ctx);
    if (s)
        return s;
    for (int i = 0; i < MAXSAVED; i++)
        if (!saved[i].valid)
            return &saved[i];
    fprintf(stderr, "[os] out of context slots\n");
    exit(1);
}

void rt_save_context(Cpu *c, jmp_buf *jb) {
    Saved *s = slot(c->r[0]);
    s->ctx = c->r[0];
    s->owner = self;
    s->jb = jb;
    s->regs = *c;
    s->cpsr = rt_cpsr_ctl;
    s->valid = 1;
    c->r[0] = 0;
}
void rt_after_resume(Cpu *c) {
    (void)c; /* registers were restored by the switcher; r0 = 1 */
}

static void park(void) { /* give up the baton until someone switches back to us */
    while (!self->go)
        pthread_cond_wait(&self->cv, &baton);
    self->go = 0;
}
static void wake(HostThread *t) {
    t->go = 1;
    pthread_cond_signal(&t->cv);
}

static void *thread_main(void *p) {
    HostThread *t = p;
    self = t;
    pthread_mutex_lock(&baton);
    park();
    Cpu *c = &t->cpu;
    uint32_t ctx = t->start_ctx;
    for (int i = 0; i < 13; i++)
        c->r[i] = rt_rd32(ctx + 4 + 4 * i);
    c->r[13] = rt_rd32(ctx + 0x38);
    c->r[14] = rt_rd32(ctx + 0x3c);
    c->n = c->z = c->c = c->v = 0;
    rt_cpsr_ctl = rt_rd32(ctx) & 0xff;
    uint32_t pc = rt_rd32(ctx + 0x40) - 4;
    if (pc_env->trace_os)
        fprintf(stderr, "[os] new thread ctx %08x entry %08x arg %08x sp %08x\n", ctx, pc, c->r[0], c->r[13]);
    rt_call(c, pc);
    rt_call(c, c->r[14]); /* thread function returned: lr is OS_ExitThread */
    fprintf(stderr, "[os] guest thread fell off the end\n");
    for (;;)
        park();
    return 0; /* not reached */
}

/* OS_LoadContext(ctx): continue the thread that owns ctx; the calling thread parks (its own context was saved earlier) */
static void resume_from(Cpu *c, Saved *s) {
    *c = s->regs;
    rt_cpsr_ctl = s->cpsr;
    c->r[0] = 1;
    s->valid = 0;
    longjmp(*s->jb, 1);
}
static void load_context(Cpu *c) {
    uint32_t ctx = c->r[0];
    Saved *s = find(ctx);
    HostThread *me = self;
    if (s && s->owner == me)
        resume_from(c, s); /* loading our own context: plain longjmp */
    HostThread *target;
    if (s) {
        target = s->owner;
        target->resume = s;
    } else { /* context made by OS_InitContext: start a new host thread */
        target = calloc(1, sizeof *target);
        pthread_cond_init(&target->cv, 0);
        target->start_ctx = ctx;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 8u << 20);
        pthread_create(&target->th, &at, thread_main, target);
    }
    if (pc_env->trace_os)
        fprintf(stderr, "[os] frame %u: load ctx %08x (%s), switched from ctx? recent %08x %08x %08x\n", pc_frame, ctx,
                s ? "resume" : "new thread", rt_ring[(rt_ringpos - 4) & 65535], rt_ring[(rt_ringpos - 5) & 65535],
                rt_ring[(rt_ringpos - 6) & 65535]);
    wake(target);
    for (;;) { /* parked until some thread loads a context we own */
        park();
        if (me->resume) {
            Saved *r = me->resume;
            me->resume = 0;
            resume_from(c, r);
        }
    }
}

/* used by the interrupt return path (os_irq.c): remember where the interrupted thread continues and switch to another context */
void pc_os_save_irq_context(uint32_t ctx, jmp_buf *jb, const Cpu *regs, uint32_t cpsr) {
    Saved *s = slot(ctx);
    s->ctx = ctx;
    s->owner = self;
    s->jb = jb;
    s->regs = *regs;
    s->cpsr = cpsr;
    s->valid = 1;
}
void pc_os_load_context(Cpu *c, uint32_t ctx) {
    c->r[0] = ctx;
    load_context(c);
}

/* OS_InitContext(ctx, pc, sp): same layout as the SDK (see func at 0x02073dc8) */
static void init_context(Cpu *c) {
    uint32_t ctx = c->r[0], pc = c->r[1], sp = c->r[2];
    rt_wr32(ctx + 0x40, pc + 4);
    rt_wr32(ctx + 0x44, sp);
    sp -= 0x40;
    if (sp & 4)
        sp -= 4;
    rt_wr32(ctx + 0x38, sp);
    rt_wr32(ctx, (pc & 1) ? 0x3f : 0x1f);
    for (int i = 0; i < 13; i++)
        rt_wr32(ctx + 4 + 4 * i, 0);
    rt_wr32(ctx + 0x3c, 0);
    Saved *old = find(ctx);
    if (old)
        old->valid = 0; /* a re-initialised context no longer refers to the old run */
}

Cpu *pc_current_cpu(void) {
    return self ? &self->cpu : 0;
}

void pc_threads_start(uint32_t entry) {
    static HostThread boot;
    self = &boot;
    pthread_cond_init(&boot.cv, 0);
    main_thread = &boot;
    pthread_mutex_lock(&baton);
    boot.cpu.r[14] = 0xfffffff0;
    rt_call(&boot.cpu, entry);
    fputs("[os] entry point returned\n", stderr);
}

static void os_halt(Cpu *c) {
    /* the idle thread spins here forever: do not let it flood the trace ring (drop its own entries: OS_Halt and the interrupt disable before it) */
    for (int k = 0;
         k < 2 && rt_ringpos && (rt_ring[(rt_ringpos - 1) & 65535] == SYM_OS_Halt || rt_ring[(rt_ringpos - 1) & 65535] == 0x02074ffcu); k++)
        rt_ringpos--;
    pc_wait_irq(c, 0xffffffffu);
}

static void vblank_wrapper_trace(Cpu *c) { /* debug: who waits for VBlank (PC_TRACE_VW=frame) */
    if (pc_frame > (unsigned)atoi(pc_env->trace_vw)) {
        static int n;
        if (n++ < 60)
            fprintf(stderr, "[vw] f%u caller %08x r4 %08x r5 %08x\n", pc_frame, c->r[14], c->r[4], c->r[5]);
    }
    rt_call_original(c, SYM_func_02075078);
}
void hle_init_os(void) {
    hle_register(SYM_OS_Halt, os_halt);
    if (pc_env->trace_vw)
        hle_register(SYM_func_02075078, vblank_wrapper_trace);
    hle_register(SYM_OS_LoadContext, load_context);
    hle_register(SYM_OS_InitContext, init_context);
}

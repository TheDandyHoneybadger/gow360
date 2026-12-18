#include "rt_fiber.h"

#include <stdio.h>
#include <stdlib.h>

#if defined(_XBOX)
#include <xtl.h>

struct RtFiber { void *handle; RtFiberProc proc; void *arg; int is_main; };

static void WINAPI fiber_entry(void *p) {
    RtFiber *f = (RtFiber *)p;
    f->proc(f->arg);
    fprintf(stderr, "rt: fiber procedure returned\n");
    abort();
}

RtFiber *rt_fiber_init_main(void) {
    RtFiber *f = (RtFiber *)calloc(1, sizeof(*f));
    f->handle = ConvertThreadToFiber(NULL);
    f->is_main = 1;
    if (!f->handle) { fprintf(stderr, "rt: ConvertThreadToFiber failed\n"); exit(1); }
    return f;
}

RtFiber *rt_fiber_create(size_t stack_size, RtFiberProc proc, void *arg) {
    RtFiber *f = (RtFiber *)calloc(1, sizeof(*f));
    f->proc = proc;
    f->arg = arg;
    f->handle = CreateFiber(stack_size, fiber_entry, f);
    if (!f->handle) { fprintf(stderr, "rt: CreateFiber(%u) failed\n", (unsigned)stack_size); exit(1); }
    return f;
}

void rt_fiber_switch(RtFiber *from, RtFiber *to) {
    (void)from;
    SwitchToFiber(to->handle);
}

void rt_fiber_delete(RtFiber *f) {
    if (!f) return;
    if (!f->is_main) DeleteFiber(f->handle);
    free(f);
}

#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct RtFiber { void *handle; RtFiberProc proc; void *arg; int is_main; };

static void WINAPI fiber_entry(void *p) {
    RtFiber *f = (RtFiber *)p;
    f->proc(f->arg);
    fprintf(stderr, "rt: fiber procedure returned\n");
    abort();
}

RtFiber *rt_fiber_init_main(void) {
    RtFiber *f = (RtFiber *)calloc(1, sizeof(*f));
    f->handle = ConvertThreadToFiber(NULL);
    f->is_main = 1;
    if (!f->handle) { fprintf(stderr, "rt: ConvertThreadToFiber failed\n"); exit(1); }
    return f;
}

RtFiber *rt_fiber_create(size_t stack_size, RtFiberProc proc, void *arg) {
    RtFiber *f = (RtFiber *)calloc(1, sizeof(*f));
    f->proc = proc;
    f->arg = arg;
    /* Commit little, reserve a lot: recompiled code nests C calls as deeply as the game nests calls */
    f->handle = CreateFiberEx(64 * 1024, stack_size, FIBER_FLAG_FLOAT_SWITCH, fiber_entry, f);
    if (!f->handle) { fprintf(stderr, "rt: CreateFiberEx failed\n"); exit(1); }
    return f;
}

void rt_fiber_switch(RtFiber *from, RtFiber *to) {
    (void)from;
    SwitchToFiber(to->handle);
}

void rt_fiber_delete(RtFiber *f) {
    if (!f) return;
    if (!f->is_main) DeleteFiber(f->handle);
    free(f);
}

#elif defined(__XSDK__) || defined(RT_FIBER_PPC_ASM)
/* xsdk (Xbox 360 homebrew, GCC on 32-bit PowerPC): newlib has no ucontext, so the switch is
 * a small assembly routine. It saves what xsdk's calling convention (and SysV's, a subset)
 * makes call-saved: r14-r31 (whole 64-bit registers under -mpowerpc64, as xsdk builds),
 * f14-f31, CR, LR and v14-v31, on the outgoing stack, then loads the other stack and restores. A new
 * fiber's stack is laid out as if it had switched away at the entry of fiber_main. */
#include <stdint.h>
#include <string.h>

#ifdef _ARCH_PPC64
#define RT_STG "std"
#define RT_LDG "ld"
#else
#define RT_STG "stw"
#define RT_LDG "lwz"
#endif
#ifdef __ALTIVEC__
/* v14-v31: what xsdk's convention keeps (SysV keeps only v20-v31, a subset) */
#define RT_VR_SAVE                                                                                         \
    "\t.irp n,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n\tli 0,(304+(\\n-14)*16)\n\tstvx \\n,1,0\n\t.endr\n"
#define RT_VR_LOAD                                                                                         \
    "\t.irp n,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n\tli 0,(304+(\\n-14)*16)\n\tlvx \\n,1,0\n\t.endr\n"
#else
#define RT_VR_SAVE ""
#define RT_VR_LOAD ""
#endif
/* The frame, 592 bytes, 16-aligned, all inside the switching function's own frame (no slot of the
 * caller's is assumed, as conventions differ on where LR goes): 0 back chain, 4 LR, 8 CR,
 * 16 r14-r31 (8 bytes each, whole 64-bit registers where the target has them), 160 f14-f31,
 * 304 v14-v31. */
#define RT_FRAME 592

/* void rt_ppc_swap(void **save_sp, void *load_sp) */
__asm__(".text\n"
        "\t.align 2\n"
        "\t.globl rt_ppc_swap\n"
        "\t.type rt_ppc_swap,@function\n"
        "rt_ppc_swap:\n"
        "\tstwu 1,-592(1)\n"
        "\tmflr 0\n"
        "\tstw 0,4(1)\n"
        "\tmfcr 0\n"
        "\tstw 0,8(1)\n"
        "\t.irp n,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
        "\t" RT_STG " \\n,(16+(\\n-14)*8)(1)\n"
        "\t.endr\n"
        "\t.irp n,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
        "\tstfd \\n,(160+(\\n-14)*8)(1)\n"
        "\t.endr\n"
        RT_VR_SAVE
        "\tstw 1,0(3)\n"
        "\tmr 1,4\n"
        RT_VR_LOAD
        "\t.irp n,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
        "\tlfd \\n,(160+(\\n-14)*8)(1)\n"
        "\t.endr\n"
        "\t.irp n,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
        "\t" RT_LDG " \\n,(16+(\\n-14)*8)(1)\n"
        "\t.endr\n"
        "\tlwz 0,8(1)\n"
        "\tmtcrf 0xff,0\n"
        "\tlwz 0,4(1)\n"
        "\tmtlr 0\n"
        "\taddi 1,1,592\n"
        "\tblr\n"
        "\t.size rt_ppc_swap,.-rt_ppc_swap\n");
void rt_ppc_swap(void **save_sp, void *load_sp);

#include <pthread.h>
#include <semaphore.h>

/* Under Xenia (rt_xenon_main sets this), fibers are host threads taking turns on semaphores: Xenia tracks each guest
 * thread's stack ("stackpoints") and a stack switched under it overflows that ("Overflowed stackpoints!"). Only one
 * of them runs at a time, as with fibers. */
int rt_fiber_threads;
/* Xenia: rounds a thread that handed over spins on its flag before it sleeps on its semaphore (--fiber-spin N,
 * RT_FIBER_SPIN). The game's script coroutines yield back within microseconds, and a sleeping guest thread costs
 * an emulated kernel wait plus a wake-up by the host's scheduler on every switch. Default 20000; 0: always the
 * semaphore. */
static unsigned g_fiber_spin;
uint64_t rt_fiber_switches;

/* Read once, before the first fiber of either kind: module_start's fiber is created before the scheduler's
 * rt_fiber_init_main, and a thread already asleep on the semaphore is never woken by a spin post. */
static void fiber_setup(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *e = getenv("RT_FIBER_SPIN");
    g_fiber_spin = e ? (unsigned)strtoul(e, NULL, 10) : 20000;  /* ping-pong 40x faster than the semaphore alone */
    printf("[fiber] host threads taking turns (Xenia), not stack switches; spin %u\n", g_fiber_spin);
}  /* every switch, both kinds: rt_host_xsdk.inc reports it per frame */

/* go: 0 nothing posted, 1 posted (the fiber may run), 2 asleep on sem (a post must also sem_post) */
struct RtFiber { void *sp; uint8_t *stack; RtFiberProc proc; void *arg; int thr, dead; sem_t sem; int go; };

static void fiber_post(RtFiber *f) {
    if (!g_fiber_spin) { sem_post(&f->sem); return; }
    if (__atomic_exchange_n(&f->go, 1, __ATOMIC_ACQ_REL) == 2) sem_post(&f->sem);
}

static void fiber_wait(RtFiber *f) {
    if (!g_fiber_spin) { sem_wait(&f->sem); return; }
    for (unsigned i = 0; i < g_fiber_spin; i++) {
        if (__atomic_load_n(&f->go, __ATOMIC_RELAXED) == 1) {
            int one = 1;
            if (__atomic_compare_exchange_n(&f->go, &one, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
        }
        __asm__ volatile("" ::: "memory");
    }
    int zero = 0;
    if (!__atomic_compare_exchange_n(&f->go, &zero, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&f->go, 0, __ATOMIC_RELEASE);  /* posted meanwhile */
        return;
    }
    sem_wait(&f->sem);  /* the post that saw 2 has set go to 1 and posted */
    __atomic_store_n(&f->go, 0, __ATOMIC_RELEASE);
}

static RtFiber *volatile g_starting;

static void *fiber_thread(void *arg) {
    RtFiber *f = (RtFiber *)arg;
    fiber_wait(f);
    if (!f->dead) f->proc(f->arg);
    return NULL;  /* deleted before it ran, or its procedure ended */
}

static void __attribute__((noreturn, used)) fiber_main(void) {
    RtFiber *f = g_starting;
    f->proc(f->arg);
    fprintf(stderr, "rt: fiber procedure returned\n");
    abort();
}

RtFiber *rt_fiber_init_main(void) {
    RtFiber *f = (RtFiber *)calloc(1, sizeof(RtFiber));  /* its sp is filled in by its first switch away */
    if (rt_fiber_threads) {
        f->thr = 1;
        sem_init(&f->sem, 0, 0);
        fiber_setup();
    }
    return f;
}

RtFiber *rt_fiber_create(size_t stack_size, RtFiberProc proc, void *arg) {
    RtFiber *f = (RtFiber *)calloc(1, sizeof(*f));
    f->proc = proc;
    f->arg = arg;
    if (rt_fiber_threads) {
        fiber_setup();
        f->thr = 1;
        sem_init(&f->sem, 0, 0);
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, stack_size);
        pthread_t t;
        if (pthread_create(&t, &at, fiber_thread, f)) { fprintf(stderr, "rt: no thread for a fiber\n"); exit(1); }
        pthread_attr_destroy(&at);
        pthread_detach(t);
        return f;
    }
    f->stack = (uint8_t *)malloc(stack_size);
    if (!f->stack) { fprintf(stderr, "rt: no memory for a %u KB fiber stack\n", (unsigned)(stack_size >> 10)); exit(1); }
    /* top: a 16-byte caller frame with a null back chain; below it, a saved context whose LR
     * is fiber_main and whose registers are zero */
    uintptr_t top = ((uintptr_t)f->stack + stack_size) & ~(uintptr_t)15;
    uint8_t *caller = (uint8_t *)(top - 16), *frame = caller - RT_FRAME;
    memset(frame, 0, RT_FRAME + 16);
    *(uint32_t *)frame = (uint32_t)(uintptr_t)caller;            /* back chain */
    *(uint32_t *)(frame + 4) = (uint32_t)(uintptr_t)fiber_main;    /* LR */
    f->sp = frame;
    return f;
}

void rt_fiber_switch(RtFiber *from, RtFiber *to) {
    rt_fiber_switches++;
    if (from->thr) {
        fiber_post(to);
        fiber_wait(from);
        if (from->dead) pthread_exit(NULL);  /* deleted while switched away: woken only to end */
        return;
    }
    g_starting = to;  /* read only by a fiber's first entry, before anything else switches */
    rt_ppc_swap(&from->sp, to->sp);
}

void rt_fiber_delete(RtFiber *f) {
    if (!f) return;
    if (f->thr) {
        /* its thread waits on the semaphore: it wakes, sees it is dead and ends (one never started does too);
         * the struct stays, as the thread may still read it */
        f->dead = 1;
        fiber_post(f);
        return;
    }
    free(f->stack);
    free(f);
}

#else
#include <stdint.h>
#include <ucontext.h>

struct RtFiber { ucontext_t ctx; void *stack; RtFiberProc proc; void *arg; };

static void fiber_entry(unsigned hi, unsigned lo) {
    RtFiber *f = (RtFiber *)(((uintptr_t)hi << 32) | (uintptr_t)lo);
    f->proc(f->arg);
    fprintf(stderr, "rt: fiber procedure returned\n");
    abort();
}

RtFiber *rt_fiber_init_main(void) {
    return (RtFiber *)calloc(1, sizeof(RtFiber));
}

RtFiber *rt_fiber_create(size_t stack_size, RtFiberProc proc, void *arg) {
    RtFiber *f = (RtFiber *)calloc(1, sizeof(*f));
    f->proc = proc;
    f->arg = arg;
    f->stack = malloc(stack_size);
    getcontext(&f->ctx);
    f->ctx.uc_stack.ss_sp = f->stack;
    f->ctx.uc_stack.ss_size = stack_size;
    uintptr_t p = (uintptr_t)f;
    makecontext(&f->ctx, (void (*)(void))fiber_entry, 2, (unsigned)(p >> 32), (unsigned)p);
    return f;
}

void rt_fiber_switch(RtFiber *from, RtFiber *to) { swapcontext(&from->ctx, &to->ctx); }

void rt_fiber_delete(RtFiber *f) {
    if (!f) return;
    free(f->stack);
    free(f);
}
#endif

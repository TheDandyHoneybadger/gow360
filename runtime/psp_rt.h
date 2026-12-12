/* Minimal runtime for statically recompiled PSP code.
 * Instruction semantics mirror PPSSPP's interpreter (Core/MIPS/MIPSInt.cpp, v1.20.4). */
#pragma once
#if defined(_XBOX)
#include "rt_xbox_compat.h"
#endif
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef union { float f; uint32_t i; } RtFpr;

typedef struct RtCtx {
    uint32_t r[32];
    uint32_t hi, lo;
    RtFpr fpr[32];
    uint32_t fcr31, fpcond;
    uint32_t ic;
    /* VFPU: 128 registers, physical index = matrix*16 + column*4 + row (PPSSPP layout),
     * and control registers (S/T/D prefix, CC, INF4, RSV, REV, RCX0-7). */
    RtFpr v[128];
    uint32_t vctrl[16];
} RtCtx;

/* Resets a CPU context, including the VFPU prefix/control defaults. */
void rt_ctx_init(RtCtx *c);
/* Executes one VFPU instruction (rt_vfpu.c). Branches (bvf/bvt) are emitted as C. */
void rt_vfpu(RtCtx *c, uint32_t op, uint32_t pc);
#define RT_VFPU_CC(c, i) (((c)->vctrl[3] >> (i)) & 1)

typedef void (*RtFunc)(RtCtx *c);
typedef struct { uint32_t addr; RtFunc fn; } RtFuncEntry;

/* Generated per game */
extern const RtFuncEntry rt_funcs[];
extern const size_t rt_funcs_count;
extern const char *const RT_GAME_ID;
extern const char *const RT_MODULE_NAME;
extern const uint32_t RT_IMAGE_BASE, RT_IMAGE_SIZE, RT_ENTRY, RT_GP;

/* ---- Host memory model --------------------------------------------------------------------
 * The guest is little-endian, and its memory is kept in that byte order on every host.
 * RT_SPLIT_MEMORY (both Xbox 360 builds): no 512 MB arena (that is the whole console); only
 *   the regions the PSP has are allocated: 32 MB RAM, 2 MB VRAM, 16 KB scratchpad.
 * RT_BIG_ENDIAN_HOST: 16/32-bit guest values are byte-swapped on load and store; on the
 *   Xenon that is one lwbrx/stwbrx (XDK intrinsics, or GCC turning bswap+load into them). */
#if defined(_XBOX) || defined(__XSDK__)
#define RT_SPLIT_MEMORY 1
#endif
#if defined(_XBOX) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define RT_BIG_ENDIAN_HOST 1
#endif

#if defined(_XBOX)
#define RT_INLINE static __forceinline
RT_INLINE uint32_t rt_ld16(const void *p) { return __loadshortbytereverse(0, p); }
RT_INLINE uint32_t rt_ld32(const void *p) { return __loadwordbytereverse(0, p); }
RT_INLINE void rt_st16(void *p, uint32_t v) { __storeshortbytereverse((unsigned short)v, 0, p); }
RT_INLINE void rt_st32(void *p, uint32_t v) { __storewordbytereverse(v, 0, p); }
#elif defined(RT_BIG_ENDIAN_HOST)
#define RT_INLINE static inline __attribute__((always_inline))
RT_INLINE uint32_t rt_ld16(const void *p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
RT_INLINE uint32_t rt_ld32(const void *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
RT_INLINE void rt_st16(void *p, uint32_t v) { uint16_t t = __builtin_bswap16((uint16_t)v); memcpy(p, &t, 2); }
RT_INLINE void rt_st32(void *p, uint32_t v) { uint32_t t = __builtin_bswap32(v); memcpy(p, &t, 4); }
#else
#define RT_INLINE static inline
RT_INLINE uint32_t rt_ld16(const void *p) { uint16_t v; memcpy(&v, p, 2); return v; }
RT_INLINE uint32_t rt_ld32(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }
RT_INLINE void rt_st16(void *p, uint32_t v) { uint16_t t = (uint16_t)v; memcpy(p, &t, 2); }
RT_INLINE void rt_st32(void *p, uint32_t v) { memcpy(p, &v, 4); }
#endif

#define RT_ADDR_MASK 0x1FFFFFFFu
#if defined(RT_SPLIT_MEMORY)
extern uint8_t *rt_ram, *rt_vram, *rt_scratch;
#define RT_RAM_BASE    0x08000000u
#define RT_RAM_SIZE    0x02000000u   /* 32 MB main RAM (kernel + user) */
#define RT_VRAM_BASE   0x04000000u
#define RT_VRAM_SIZE   0x00200000u   /* 2 MB eDRAM, mirrors folded */
#define RT_SCRATCH_SIZE 0x00004000u  /* 16 KB scratchpad at 0x00010000 */
RT_INLINE uint8_t *rt_ptr(uint32_t a) {
    a &= RT_ADDR_MASK;
    if (a >= RT_RAM_BASE) return rt_ram + ((a - RT_RAM_BASE) & (RT_RAM_SIZE - 1));
    if (a >= RT_VRAM_BASE) return rt_vram + (a & (RT_VRAM_SIZE - 1));
    return rt_scratch + (a & (RT_SCRATCH_SIZE - 1));
}
#else
/* Guest memory: a flat arena indexed by the PSP physical address (mirrors masked off). */
extern uint8_t *rt_mem;
#define RT_ARENA_SIZE 0x20000000u
RT_INLINE uint8_t *rt_ptr(uint32_t a) { return rt_mem + (a & RT_ADDR_MASK); }
#endif

RT_INLINE uint32_t rt_r32(uint32_t a) { return rt_ld32(rt_ptr(a)); }
RT_INLINE uint32_t rt_r16(uint32_t a) { return rt_ld16(rt_ptr(a)); }
RT_INLINE uint32_t rt_r8(uint32_t a) { return *rt_ptr(a); }
RT_INLINE void rt_w32(uint32_t a, uint32_t v) { rt_st32(rt_ptr(a), v); }
RT_INLINE void rt_w16(uint32_t a, uint16_t v) { rt_st16(rt_ptr(a), v); }
RT_INLINE void rt_w8(uint32_t a, uint8_t v) { *rt_ptr(a) = v; }

static inline float rt_ldf(const void *p) { uint32_t u = rt_ld32(p); float f; memcpy(&f, &u, 4); return f; }
/* Host arrays <-> guest memory, element by element. */
static inline void rt_w16n(uint32_t a, const int16_t *s, size_t n) { size_t i; for (i = 0; i < n; i++) rt_w16(a + 2u * (uint32_t)i, (uint16_t)s[i]); }
static inline void rt_w32n(uint32_t a, const uint32_t *s, size_t n) { size_t i; for (i = 0; i < n; i++) rt_w32(a + 4u * (uint32_t)i, s[i]); }

static inline uint32_t rt_lwl(uint32_t a, uint32_t rt) {
    uint32_t shift = (a & 3) * 8, mem = rt_r32(a & ~3u);
    return (rt & (0x00ffffffu >> shift)) | (mem << (24 - shift));
}
static inline uint32_t rt_lwr(uint32_t a, uint32_t rt) {
    uint32_t shift = (a & 3) * 8, mem = rt_r32(a & ~3u);
    return (rt & (0xffffff00u << (24 - shift))) | (mem >> shift);
}
static inline void rt_swl(uint32_t a, uint32_t rt) {
    uint32_t shift = (a & 3) * 8, mem = rt_r32(a & ~3u);
    rt_w32(a & ~3u, (rt >> (24 - shift)) | (mem & (0xffffff00u << shift)));
}
static inline void rt_swr(uint32_t a, uint32_t rt) {
    uint32_t shift = (a & 3) * 8, mem = rt_r32(a & ~3u);
    rt_w32(a & ~3u, (rt << shift) | (mem & (0x00ffffffu >> (24 - shift))));
}

static inline uint32_t rt_rotr(uint32_t v, uint32_t s) { s &= 31; return s ? (v >> s) | (v << (32 - s)) : v; }
static inline uint32_t rt_clz32(uint32_t v) { uint32_t n = 0; if (!v) return 32; while (!(v & 0x80000000u)) { v <<= 1; n++; } return n; }
static inline uint32_t rt_bswap32(uint32_t v) { return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24); }
static inline uint32_t rt_bitrev(uint32_t v) { uint32_t t = 0; for (int i = 0; i < 32; i++) if (v & (1u << i)) t |= 0x80000000u >> i; return t; }

static inline void rt_set_hilo(RtCtx *c, uint64_t v) { c->lo = (uint32_t)v; c->hi = (uint32_t)(v >> 32); }
static inline uint64_t rt_hilo(RtCtx *c) { return ((uint64_t)c->hi << 32) | c->lo; }
static inline void rt_mult(RtCtx *c, uint32_t a, uint32_t b) { rt_set_hilo(c, (uint64_t)((int64_t)(int32_t)a * (int64_t)(int32_t)b)); }
static inline void rt_multu(RtCtx *c, uint32_t a, uint32_t b) { rt_set_hilo(c, (uint64_t)a * b); }
static inline void rt_madd(RtCtx *c, uint32_t a, uint32_t b) { rt_set_hilo(c, (uint64_t)((int64_t)rt_hilo(c) + (int64_t)(int32_t)a * (int64_t)(int32_t)b)); }
static inline void rt_maddu(RtCtx *c, uint32_t a, uint32_t b) { rt_set_hilo(c, rt_hilo(c) + (uint64_t)a * b); }
static inline void rt_msub(RtCtx *c, uint32_t a, uint32_t b) { rt_set_hilo(c, (uint64_t)((int64_t)rt_hilo(c) - (int64_t)(int32_t)a * (int64_t)(int32_t)b)); }
static inline void rt_msubu(RtCtx *c, uint32_t a, uint32_t b) { rt_set_hilo(c, rt_hilo(c) - (uint64_t)a * b); }
static inline void rt_div(RtCtx *c, uint32_t ua, uint32_t ub) {
    int32_t a = (int32_t)ua, b = (int32_t)ub;
    if (a == INT32_MIN && b == -1) { c->lo = 0x80000000u; c->hi = 0xFFFFFFFFu; }
    else if (b != 0) { c->lo = (uint32_t)(a / b); c->hi = (uint32_t)(a % b); }
    else { c->lo = a < 0 ? 1u : 0xFFFFFFFFu; c->hi = ua; }
}
static inline void rt_divu(RtCtx *c, uint32_t a, uint32_t b) {
    if (b != 0) { c->lo = a / b; c->hi = a % b; }
    else { c->lo = a <= 0xFFFFu ? 0xFFFFu : 0xFFFFFFFFu; c->hi = a; }
}

/* Float -> int conversions. NaN/Inf follow PPSSPP; finite overflow saturates (no C UB). */
static inline uint32_t rt_f2i_sat(double v) {
    if (v >= 2147483648.0) return 0x7FFFFFFFu;
    if (v < -2147483648.0) return 0x80000000u;
    return (uint32_t)(int32_t)v;
}
static inline int rt_nan_or_inf(float f) { return isnan(f) || isinf(f); }
static inline uint32_t rt_special_w(float f) { return (isinf(f) && f < 0.0f) ? 0x80000000u : 0x7FFFFFFFu; }
static inline uint32_t rt_round_w_s(float f) { return rt_nan_or_inf(f) ? rt_special_w(f) : rt_f2i_sat(floorf(f + 0.5f)); }
static inline uint32_t rt_trunc_w_s(float f) { return rt_nan_or_inf(f) ? rt_special_w(f) : rt_f2i_sat(f >= 0.0f ? floorf(f) : ceilf(f)); }
static inline uint32_t rt_ceil_w_s(float f) { return rt_nan_or_inf(f) ? rt_special_w(f) : rt_f2i_sat(ceilf(f)); }
static inline uint32_t rt_floor_w_s(float f) { return rt_nan_or_inf(f) ? rt_special_w(f) : rt_f2i_sat(floorf(f)); }
static inline uint32_t rt_cvt_w_s(RtCtx *c, float f) {
    if (rt_nan_or_inf(f)) return rt_special_w(f);
    switch (c->fcr31 & 3) {
    case 0: return rt_f2i_sat(rintf(f));
    case 1: return rt_f2i_sat((double)f);
    case 2: return rt_f2i_sat(ceilf(f));
    default: return rt_f2i_sat(floorf(f));
    }
}
static inline uint32_t rt_cfc1(RtCtx *c, int fs) {
    if (fs == 31) { c->fcr31 = (c->fcr31 & ~(1u << 23)) | ((c->fpcond & 1) << 23); return c->fcr31; }
    return fs == 0 ? 0x00003351u : 0;  /* FCR0 value used by PPSSPP */
}
static inline void rt_ctc1(RtCtx *c, int fs, uint32_t v) {
    if (fs == 31) { c->fcr31 = v & 0x0181FFFFu; c->fpcond = (v >> 23) & 1; }
}

/* Implemented in rt_core.c / rt_hle.c */
void rt_call(RtCtx *c, uint32_t addr);
/* Calls guest code from HLE with up to 8 arguments; returns v0 and restores the caller's registers. */
uint32_t rt_call_guest(RtCtx *c, uint32_t addr, int nargs, const uint32_t *args);
/* Game coroutine context switch on host fibers (rt_coro.c; wired in by recomp/runtime_funcs.json). */
void rt_co_switch(RtCtx *c, uint32_t swap_slot, uint32_t cur_slot);
void rt_co_report(void);
/* Ghost of Sparta: FUN_00261854, animation controllers slower than 0.5 ms per frame (rt_gamefix.c) */
void rt_gos_advance_controller(RtCtx *c);
void rt_bad_jump(RtCtx *c, uint32_t pc, uint32_t target);
void rt_trap(RtCtx *c, uint32_t pc, uint32_t word, const char *what);
void rt_hle(RtCtx *c, uint32_t nid, const char *lib, const char *name);

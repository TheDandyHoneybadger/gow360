// What the VU1 programs compiled ahead of time call: this port's version of the decomp's runtime/vu1/vu1_aot_rt.h, for
// VMX (and SSE2, or neither, to test it). The names are those its generator writes (prepare.py: aotgen).
//
// The decomp's works in SSE's round toward zero, which gives the interpreter's very bits. VMX floats only round to
// nearest, so here a product or a sum may differ in its last bit; what leaves the range of ordinary floats is done
// again lane by lane by the interpreter's own arithmetic (`again`). With P3FES360_VU1_EXACT everything goes that way,
// which is how the tests hold all the rest against the interpreter.
#pragma once

#include "vu1/counts.h"
#include "p3fes/vu1/vu1_aot.h"
#include "vec.h"
#include "vu1_semantics.h"

#include <cstddef>
#include <cstring>

#define P3FES_VU1_BLOCK static __attribute__((noinline))

// To block `fn`, number `n`: its fast version, or for a while after that was no use the careful one. Straight there if
// the compiler can promise it, for a jump by a table costs Xenia a search and the Xenon a wrong guess.
#define P3FES_VU1_PICK(fn) (fn##_wait.left ? (--fn##_wait.left, fn<false>(s, host, c)) : fn<true>(s, host, c))
#if __GNUC__ >= 15 && !defined(__clang__)
#define P3FES_VU1_GO(fn, n)                                      \
    {                                                            \
        if (__builtin_expect(fn##_wait.left != 0, 0)) {               \
            --fn##_wait.left;                                    \
            [[gnu::musttail]] return fn<false>(s, host, c);      \
        }                                                        \
        [[gnu::musttail]] return fn<true>(s, host, c);           \
    }
#else
#define P3FES_VU1_GO(fn, n) return n
#endif
#define P3FES_VU1_REDO(fn)                                       \
    {                                                            \
        g.undo(s, c);                                            \
        fn##_wait.failed(c);                                     \
        return fn<false>(s, host, c);                            \
    }

namespace p3fes::vu1::aot {

using namespace ::p3fes::vu1::sem;
using namespace ::p3fes360::vec;

using V = U4;  // a register's four words, x first

#ifdef P3FES360_VU1_EXACT
inline constexpr bool kExact = true;
#else
inline constexpr bool kExact = false;
#endif

// ---- the processor's float mode: denormals are zero ----
#if defined(__ALTIVEC__)
struct CsrScope {  // VSCR's NJ bit; nothing here wants it off
    unsigned saved = 0;
    CsrScope() noexcept { vec_mtvscr((__vector unsigned int){0, 0, 0, 0x10000}); }
};
struct CsrHost {
    explicit CsrHost(unsigned) noexcept {}
};
#elif defined(__SSE2__)
struct CsrScope {
    unsigned saved = _mm_getcsr();
    CsrScope() noexcept { _mm_setcsr(saved | 0x8040u); }
    ~CsrScope() { _mm_setcsr(saved); }
    CsrScope(const CsrScope&) = delete;
};
struct CsrHost {  // the mode as it was, for a call out of a program
    unsigned mine = _mm_getcsr();
    explicit CsrHost(unsigned host) noexcept { _mm_setcsr(host); }
    ~CsrHost() { _mm_setcsr(mine); }
    CsrHost(const CsrHost&) = delete;
};
#else
struct CsrScope {
    unsigned saved = 0;
    CsrScope() noexcept {}
};
struct CsrHost {
    explicit CsrHost(unsigned) noexcept {}
};
#define P3FES360_NO_FLOAT_MODE
#endif

// ---- registers and data memory ----
static_assert(offsetof(VU1State, vf) % 16 == 0 && offsetof(VU1State, acc) % 16 == 0 && offsetof(VU1State, data) % 16 == 0 &&
              alignof(VU1State) >= 16);

P3_VEC V splat(u32 x) noexcept { return V{x, x, x, x}; }
P3_VEC F4 F(V v) noexcept { return (F4)v; }
P3_VEC V kAbsV() noexcept { return splat(0x7FFFFFFFu); }
P3_VEC V kSignV() noexcept { return splat(0x80000000u); }
P3_VEC V kExpV() noexcept { return splat(0x7F800000u); }
// What the generator writes itself.
P3_VEC V _mm_and_si128(V a, V b) noexcept { return a & b; }
P3_VEC V _mm_setzero_si128() noexcept { return V{}; }

P3_VEC V ld(const u32 (&r)[4]) noexcept { return *reinterpret_cast<const V*>(r); }
P3_VEC void st(u32 (&r)[4], V v) noexcept { *reinterpret_cast<V*>(r) = v; }
P3_VEC V vf0() noexcept { return V{0, 0, 0, fp::kOne}; }

template <u32 D>
P3_VEC V dmask() noexcept {  // ones in the lanes of the dest field D (x is bit 3)
    return V{D & 8u ? ~0u : 0u, D & 4u ? ~0u : 0u, D & 2u ? ~0u : 0u, D & 1u ? ~0u : 0u};
}
template <u32 D>
P3_VEC V blend(V old, V now) noexcept {
    if constexpr (D == 15u) return now;
    else if constexpr (D == 0u) return old;
    else return (V)(dmask<D>() ? now : old);
}
template <int L>
P3_VEC u32 lane(V v) noexcept { return v[L]; }
template <int L>
P3_VEC V bc(V v) noexcept { return __builtin_shufflevector(v, v, L, L, L, L); }
P3_VEC V mr32(V v) noexcept { return __builtin_shufflevector(v, v, 1, 2, 3, 0); }
P3_VEC V yzx(V v) noexcept { return __builtin_shufflevector(v, v, 1, 2, 0, 3); }
P3_VEC V zxy(V v) noexcept { return __builtin_shufflevector(v, v, 2, 0, 1, 3); }

P3_VEC V words_swapped(V v) noexcept {  // between memory's little-endian words and values
    if constexpr (!kBigEndianHost) return v;
    const U16 b = (U16)v;
    return (V)__builtin_shufflevector(b, b, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}
P3_VEC u8* qw(VU1State& s, u32 index) noexcept { return s.data + (index & (kDataQwords - 1u)) * 16u; }
P3_VEC V ldq(const u8* q) noexcept { return words_swapped(*reinterpret_cast<const V*>(q)); }
template <u32 D>
P3_VEC V lq(V old, const u8* q) noexcept { return blend<D>(old, ldq(q)); }
template <u32 D>
P3_VEC void sq(u8* q, V v) noexcept {
    V& m = *reinterpret_cast<V*>(q);
    m = blend<D>(m, words_swapped(v));
}
template <u32 D>
P3_VEC u32 ilw(const u8* q) noexcept {  // the low half of the first dest lane
    const u16 v = *reinterpret_cast<const u16*>(q + (D & 8u ? 0 : D & 4u ? 4 : D & 2u ? 8 : 12));
    return kBigEndianHost ? __builtin_bswap16(v) : v;
}
template <u32 D>
P3_VEC void isw(u8* q, u32 v) noexcept {
    if constexpr (kBigEndianHost) v = __builtin_bswap32(v);
    u32* w = reinterpret_cast<u32*>(q);
    if constexpr ((D & 8u) != 0) w[0] = v;
    if constexpr ((D & 4u) != 0) w[1] = v;
    if constexpr ((D & 2u) != 0) w[2] = v;
    if constexpr ((D & 1u) != 0) w[3] = v;
}

#ifdef P3FES360_VU1_CHECK
extern u32 g_vu1_found, g_vu1_missed;
inline constexpr bool kAlwaysFast = true;
#else
inline constexpr bool kAlwaysFast = kExact;
#endif
struct Ctx;
// Whether to go without a block's fast version for a while. One failure says little; if it fails again soon after it was
// tried again, it is left alone twice as long each time.
struct Backoff {
    u32 left = 0, level = 0, run = 0;
    u64 at = 0;
    inline void failed(const Ctx& c) noexcept;
};

// ---- fast blocks ----
// A block of a program comes in two versions. The careful one looks at every result and has the interpreter's arithmetic
// do again what left the range of floats. Each look is a branch, for which the Xenon waits and at which Xenia gives up
// what it holds in registers. The fast one only gathers whether any look would have failed, and asks once, before what
// cannot be undone and before the block's results are stored; if so it takes back what it wrote to memory, and the
// careful version runs the block from its beginning. Registers are untouched until a block's end.
template <bool Fast, int Quads = 0, int Words = 0, bool Consts = false>
struct Guard;

template <int Quads, int Words, bool Consts>
struct Guard<false, Quads, Words, Consts> {
    u32& status;
    explicit Guard(VU1State& s) noexcept : status(s.status) {}
    static constexpr bool bad() noexcept { return false; }
    P3_VEC void begin(const VU1State&, const V&) noexcept {}
    P3_VEC void commit() noexcept {}
    P3_VEC void keep(u8*) noexcept {}
    P3_VEC void keep_word(u32&) noexcept {}
    template <class C>
    P3_VEC void undo(VU1State&, C&) noexcept {}
};

template <int Quads, int Words, bool Consts>
struct Guard<true, Quads, Words, Consts> {
    V high;  // the largest magnitude seen, as an integer
#ifdef P3FES360_VU1_CHECK
    V unseen;
#endif
    V was[Quads + 1];
    V* at[Quads + 1];
    u32 word_was[Words + 1];
    u32* word_at[Words + 1];
    int quads, words;
    bool done;  // nothing before here is going to be undone
    u32 mh, ch, i, p;
    V i_all;

    explicit Guard(VU1State&) noexcept {}
    P3_VEC void begin(const VU1State& s, const V& ci) noexcept {
        high = V{};
#ifdef P3FES360_VU1_CHECK
        unseen = V{};
#endif
        quads = words = 0;
        done = false;
        if constexpr (Words != 0) mh = s.pipe.mh, ch = s.pipe.ch;
        if constexpr (Consts) i = s.i, p = s.p, i_all = ci;
    }
    P3_VEC void see(V magnitude) noexcept {
#if defined(__ALTIVEC__)
        high = (V)vec_max((__vector unsigned int)high, (__vector unsigned int)magnitude);
#else
        high = (V)(magnitude > high ? magnitude : high);
#endif
    }
    P3_VEC bool bad() const noexcept {
        const V limit = {0x7F7FFFFFu, 0x7F7FFFFFu, 0x7F7FFFFFu, 0x7F7FFFFFu};
#ifdef P3FES360_VU1_CHECK  // vu1_looks_test: what was not looked at must be seen elsewhere
        const V hidden = (V)(unseen > limit), seen = (V)(high > limit);
        if (hidden[0] | hidden[1] | hidden[2] | hidden[3]) ++(seen[0] | seen[1] | seen[2] | seen[3] ? g_vu1_found : g_vu1_missed);
#endif
#if defined(__ALTIVEC__)
        return __builtin_expect(vec_any_gt((__vector unsigned int)high, (__vector unsigned int)limit), 0);
#else
        const V over = (V)(high > limit);
        return __builtin_expect((over[0] | over[1] | over[2] | over[3]) != 0, 0);
#endif
    }
    P3_VEC void commit() noexcept {
        done = true;
        high = V{};
#ifdef P3FES360_VU1_CHECK
        unseen = V{};
#endif
    }
    P3_VEC void keep(u8* q) noexcept {
        if (done) return;
        V* m = reinterpret_cast<V*>(reinterpret_cast<std::uintptr_t>(q) & ~std::uintptr_t{15});
        at[quads] = m;
        was[quads++] = *m;
    }
    P3_VEC void keep_word(u32& w) noexcept {
        if (done) return;
        word_at[words] = &w;
        word_was[words++] = w;
    }
    template <class C>
    P3_VEC void undo(VU1State& s, C& c) noexcept {
        while (quads > 0) --quads, *at[quads] = was[quads];
        while (words > 0) --words, *word_at[words] = word_was[words];
        if constexpr (Words != 0) s.pipe.mh = mh, s.pipe.ch = ch;
        if constexpr (Consts) s.i = i, s.p = p, c.i = i_all;
    }
};
template <u32 D, class G>
P3_VEC void sq(G& g, u8* q, V v) noexcept {
    g.keep(q);
    sq<D>(q, v);
}
template <u32 D, class G>
P3_VEC void isw(G& g, u8* q, u32 v) noexcept {
    g.keep(q);
    isw<D>(q, v);
}

// ---- arithmetic ----
// Whether a lane is infinite or no number: an operand had the PS2's highest exponent, or the result overflowed.
P3_VEC bool out_of_range(V r) noexcept {
#if defined(__ALTIVEC__)
    return !vec_all_in((__vector float)r, (__vector float)p3fes360::vec::splat(3.40282347e38f));
#elif defined(__SSE2__)
    return _mm_movemask_epi8((__m128i)((I4)(r & kAbsV()) > (I4)splat(0x7F7FFFFFu))) != 0;
#else
    const V m = r & kExpV();
    return m[0] == 0x7F800000u || m[1] == 0x7F800000u || m[2] == 0x7F800000u || m[3] == 0x7F800000u;
#endif
}
P3_VEC bool any(I4 mask) noexcept {  // of lanes all ones or all zeros
#if defined(__ALTIVEC__)
    return vec_any_ne((__vector signed int)mask, (__vector signed int)I4{});
#elif defined(__SSE2__)
    return _mm_movemask_epi8((__m128i)mask) != 0;
#else
    return (mask[0] | mask[1] | mask[2] | mask[3]) != 0;
#endif
}

P3_VEC I4 normal(V x) noexcept { return (x & kExpV()) != 0u; }
P3_VEC V vflush(V x) noexcept { return x & ((V)normal(x) | kSignV()); }  // times 1: a denormal is a zero of its sign
P3_VEC V vaddz(V x) noexcept { return x & (V)normal(x); }                // plus +0

enum class Op : int { Mul, Add, Madd, Msub };
P3_VEC V calc(Op op, V acc, V a, V b) noexcept {
#ifdef P3FES360_NO_FLOAT_MODE
    acc = vflush(acc), a = vflush(a), b = vflush(b);
#endif
    switch (op) {
    case Op::Mul: return (V)(F(a) * F(b));
    case Op::Add: return (V)(F(a) + F(b));
#if defined(__ALTIVEC__)
    case Op::Madd: return (V)vec_madd((__vector float)a, (__vector float)b, (__vector float)acc);
#else
    case Op::Madd: return (V)(F(acc) + F(a) * F(b));
#endif
    // Two roundings: a cross product of equal products has to be zero, as the programs test its sign.
    case Op::Msub: return (V)(F(acc) - F(a) * F(b));
    }
    __builtin_unreachable();
}

// The dest lanes of an operation by the interpreter's arithmetic. An overflow sets the sticky bit OS.
template <bool Exact>
__attribute__((noinline, cold)) V do_again(Op op, u32 dest, V acc, V a, V b, u32& status) noexcept {
    ++detail::g_aot_slow_ops;
    if constexpr (!Exact) {
        // Most often it is an unused bone's row times a weight of zero, which is zero.
        if (op != Op::Add) {
            const V zero = (V)(((a & kExpV()) == 0u) | ((b & kExpV()) == 0u));
            const V r = calc(op, acc, a & ~zero, b & ~zero);
            const V lanes = {dest & 8u ? ~0u : 0u, dest & 4u ? ~0u : 0u, dest & 2u ? ~0u : 0u, dest & 1u ? ~0u : 0u};
            if (!out_of_range(r & lanes)) return op == Op::Mul ? (V)(zero ? (a ^ b) & kSignV() : r) : r;
        }
    }
    V r = {};
    for (int i = 0; i < 4; ++i) {
        if (!sem::lane(dest, i)) continue;
        u32 v = 0;
        switch (op) {
        case Op::Mul: v = fp::mul(a[i], b[i]); break;
        case Op::Add: v = fp::add(a[i], b[i]); break;
        case Op::Madd: v = fp::add(acc[i], fp::mul(a[i], b[i])); break;
        case Op::Msub: v = fp::sub(acc[i], fp::mul(a[i], b[i])); break;
        }
        if ((v & fp::kAbs) == fp::kAbs) status |= 0x200u;
        r[i] = v;
    }
    return r;
}
inline __attribute__((noinline, cold)) V do_q_again(bool root, u32 a, u32 b, u32& status) noexcept {
    const fp::Result r = root ? fp::rsqrt(a, b) : fp::div(a, b);
    if (r.invalid) status |= 0x20u;
    return splat(r.value);
}
// Calls of those are many and seldom made. On the PowerPC compat/vu1/again.cpp saves every register around them, so that
// a block, which holds its program's in all there are, need not: that took three quarters of a careful block's code, and
// of the time Xenia takes to translate it. (r12: the linker's, on the way to a function too far for a jump.)
inline constexpr u32 kDiv = 4, kRsqrt = 5;  // after those of Op
#if defined(__ALTIVEC__)
P3_VEC V far(u32 what, V acc, V a, V b, u32& status) noexcept {
    register __vector unsigned int v2 __asm__("v2") = (__vector unsigned int)acc;
    register __vector unsigned int v3 __asm__("v3") = (__vector unsigned int)a;
    register __vector unsigned int v4 __asm__("v4") = (__vector unsigned int)b;
    register u32 r3 __asm__("r3") = what | (kExact ? 0x100u : 0u);
    register u32* r4 __asm__("r4") = &status;
    __asm__("bl p3fes360_vu1_again" : "+v"(v2) : "v"(v3), "v"(v4), "r"(r3), "r"(r4)
            : "lr", "ctr", "r12", "xer", "cr0", "cr1", "cr5", "cr6", "cr7", "memory", "fr0", "fr1", "fr2", "fr3", "fr4", "fr5", "fr6", "fr7", "fr8",
              "fr9", "fr10", "fr11", "fr12", "fr13");
    return (V)v2;
}
P3_VEC V again(Op op, u32 dest, V acc, V a, V b, u32& status) noexcept { return far(static_cast<u32>(op) | dest << 4, acc, a, b, status); }
P3_VEC V q_again(VU1State& s, bool root, V a, V b) noexcept { return far(root ? kRsqrt : kDiv, a, a, b, s.status); }
#else
P3_VEC V again(Op op, u32 dest, V acc, V a, V b, u32& status) noexcept { return do_again<kExact>(op, dest, acc, a, b, status); }
P3_VEC V q_again(VU1State& s, bool root, V a, V b) noexcept { return do_q_again(root, a[0], b[0], s.status); }
#endif
template <u32 D>
P3_VEC V fmac(Op op, V acc, V a, V b, u32& status) noexcept {
    if constexpr (kExact) return again(op, D, acc, a, b, status);
    const V r = calc(op, acc, a, b);
    if (__builtin_expect(out_of_range(D == 15u ? r : r & dmask<D>()), 0)) return again(op, D, acc, a, b, status);
    return r;
}
template <u32 D>
P3_VEC V vmul(V a, V b, u32& o, u32) noexcept { return fmac<D>(Op::Mul, a, a, b, o); }
template <u32 D>
P3_VEC V vadd(V a, V b, u32& o, u32) noexcept { return fmac<D>(Op::Add, a, a, b, o); }
template <u32 D>
P3_VEC V vsub(V a, V b, u32& o, u32) noexcept { return fmac<D>(Op::Add, a, a, b ^ kSignV(), o); }
template <u32 D>
P3_VEC V vmadd(V acc, V a, V b, u32& o, u32) noexcept { return fmac<D>(Op::Madd, acc, a, b, o); }
template <u32 D>
P3_VEC V vmsub(V acc, V a, V b, u32& o, u32) noexcept { return fmac<D>(Op::Msub, acc, a, b, o); }

// The same in a block, careful or fast.
template <u32 D, int Q, int W, bool K>
P3_VEC V fmac(Op op, V acc, V a, V b, Guard<false, Q, W, K>& g) noexcept { return fmac<D>(op, acc, a, b, g.status); }
template <u32 D, int Q, int W, bool K>
P3_VEC V fmac(Op op, V acc, V a, V b, Guard<true, Q, W, K>& g) noexcept {
    if constexpr (kExact) {  // the tests: the exact result, and now and then a block to do again for no reason
        static u32 n = 0;
        u32 overflow = 0;
        const V r = again(op, D, acc, a, b, overflow);
        if (overflow || ++n % 41 == 0) g.see(splat(~0u));
        return r;
    }
    const V r = calc(op, acc, a, b);
    g.see(r & kAbsV() & dmask<D>());
    return r;
}
// A result that goes into others that are looked at before anything depends on it.
template <class G>
struct Quiet {
    G& g;
};
template <bool F, int Q, int W, bool K>
P3_VEC auto quiet(Guard<F, Q, W, K>& g) noexcept { return Quiet<Guard<F, Q, W, K>>{g}; }
template <u32 D, bool F, int Q, int W, bool K>
P3_VEC V fmac(Op op, V acc, V a, V b, Quiet<Guard<F, Q, W, K>> q) noexcept {
    if constexpr (F && !kExact) {
        const V r = calc(op, acc, a, b);
#ifdef P3FES360_VU1_CHECK
        q.g.unseen = (V)((r & kAbsV() & dmask<D>()) > q.g.unseen ? (r & kAbsV() & dmask<D>()) : q.g.unseen);
#endif
        return r;
    }
    else return fmac<D>(op, acc, a, b, q.g);
}
template <u32 D, class G>
P3_VEC V vmul(V a, V b, Quiet<G> g, u32) noexcept { return fmac<D>(Op::Mul, a, a, b, g); }
template <u32 D, class G>
P3_VEC V vadd(V a, V b, Quiet<G> g, u32) noexcept { return fmac<D>(Op::Add, a, a, b, g); }
template <u32 D, class G>
P3_VEC V vsub(V a, V b, Quiet<G> g, u32) noexcept { return fmac<D>(Op::Add, a, a, b ^ kSignV(), g); }
template <u32 D, class G>
P3_VEC V vmadd(V acc, V a, V b, Quiet<G> g, u32) noexcept { return fmac<D>(Op::Madd, acc, a, b, g); }
template <u32 D, class G>
P3_VEC V vmsub(V acc, V a, V b, Quiet<G> g, u32) noexcept { return fmac<D>(Op::Msub, acc, a, b, g); }

template <u32 D, bool F, int Q, int W, bool K>
P3_VEC V vmul(V a, V b, Guard<F, Q, W, K>& g, u32) noexcept { return fmac<D>(Op::Mul, a, a, b, g); }
template <u32 D, bool F, int Q, int W, bool K>
P3_VEC V vadd(V a, V b, Guard<F, Q, W, K>& g, u32) noexcept { return fmac<D>(Op::Add, a, a, b, g); }
template <u32 D, bool F, int Q, int W, bool K>
P3_VEC V vsub(V a, V b, Guard<F, Q, W, K>& g, u32) noexcept { return fmac<D>(Op::Add, a, a, b ^ kSignV(), g); }
template <u32 D, bool F, int Q, int W, bool K>
P3_VEC V vmadd(V acc, V a, V b, Guard<F, Q, W, K>& g, u32) noexcept { return fmac<D>(Op::Madd, acc, a, b, g); }
template <u32 D, bool F, int Q, int W, bool K>
P3_VEC V vmsub(V acc, V a, V b, Guard<F, Q, W, K>& g, u32) noexcept { return fmac<D>(Op::Msub, acc, a, b, g); }

// fp::key: the order of the values as integers
P3_VEC I4 keys(V x) noexcept {
    const I4 s = (I4)x >> 31;
    return (((I4)(x & kAbsV()) & normal(x)) ^ s) - s;
}
P3_VEC V vmax(V a, V b) noexcept { return (V)(keys(b) > keys(a) ? b : a); }
P3_VEC V vmin(V a, V b) noexcept { return (V)(keys(a) > keys(b) ? b : a); }

template <int Frac>
P3_VEC V vftoi(V x) noexcept {
#if defined(__ALTIVEC__)
    const V r = (V)vec_cts((__vector float)x, Frac);  // saturates, but for what is no number here
    return (V)((x & kAbsV()) > kExpV() ? ((V)((I4)x >> 31) ^ 0x7FFFFFFFu) : r);
#elif defined(__SSE2__)
    const I4 r = (I4)_mm_cvttps_epi32((__m128)(F(x) * static_cast<float>(1u << Frac)));  // out of range: 0x80000000
    return (V)(r + ((r == (I4)kSignV()) & ((I4)x >= 0)));
#else
    V r;
    for (int i = 0; i < 4; ++i) r[i] = static_cast<u32>(fp::to_fixed(x[i], Frac));
    return r;
#endif
}
template <int Frac>
P3_VEC V vitof(V x) noexcept {
    if constexpr (kExact) {
        V r;
        for (int i = 0; i < 4; ++i) r[i] = fp::from_fixed(static_cast<s32>(x[i]), Frac);
        return r;
    }
#if defined(__ALTIVEC__)
    return (V)vec_ctf((__vector signed int)x, Frac);
#else
    return (V)(__builtin_convertvector((I4)x, F4) * (1.0f / static_cast<float>(1u << Frac)));
#endif
}

// ---- flags ----
P3_VEC u32 all_bits(V v) noexcept {  // of the four lanes together
    v |= __builtin_shufflevector(v, v, 2, 3, 0, 1);
    v |= __builtin_shufflevector(v, v, 1, 0, 3, 2);
    return v[0];
}
P3_VEC u32 vclip(u32 history, V s, V t) noexcept {
    const I4 k = keys(s), limit = keys(bc<3>(t) & kAbsV());
    return ((history << 6) | all_bits(((V)(k > limit) & V{1, 4, 16, 0}) | ((V)(k < -limit) & V{2, 8, 32, 0}))) & 0xFFFFFFu;
}
P3_VEC u32 mac_of(V x, u32 dest) noexcept {
    const V one = {8, 4, 2, 1};
    const V zero = (V)((x & kExpV()) == 0u) & one, sign = (V)((I4)x < 0) & (one << 4), over = (V)((x & kAbsV()) == kAbsV()) & (one << 12);
    return all_bits(zero | sign | over) & (dest * 0x1011u);
}
P3_VEC u32 status_low(u32 mac) noexcept {
    return (mac & 0x000Fu ? 1u : 0u) | (mac & 0x00F0u ? 2u : 0u) | (mac & 0x0F00u ? 4u : 0u) | (mac & 0xF000u ? 8u : 0u);
}
// Programs start only once the sticky bits ZS and SS are set, as they soon are for good: they need not be kept up then.
P3_VEC bool sticky_zs_set(const VU1State& s) noexcept { return (s.status & 0xC0u) == 0xC0u; }
// The histories a flag read later in the program looks back through.
template <class G>
P3_VEC void mac_ring(G& g, VU1State& s, u32 t, u32 mac) noexcept {
    const u32 i = s.pipe.mh++ & 7u;
    g.keep_word(s.pipe.mac_ts[i]), g.keep_word(s.pipe.mac_v[i]);
    s.pipe.mac_ts[i] = t;
    s.pipe.mac_v[i] = mac;
}
template <class G>
P3_VEC void clip_write(G& g, FlagPipe& p, u32 clip, u32 at) noexcept {
    const u32 i = p.ch & 7u;
    g.keep_word(p.clip_ts[i]), g.keep_word(p.clip_v[i]);
    pipe_set_clip(p, clip, at);
}
inline u32 mac_read(const FlagPipe& p, u32 t) noexcept {
    for (u32 k = 1;; ++k)
        if (const u32 i = (p.mh - k) & 7u; k == 8 || p.mac_ts[i] + 4u <= t) return p.mac_v[i];
}
inline u32 clip_read(const FlagPipe& p, u32 t) noexcept {
    for (u32 k = 1;; ++k)
        if (const u32 i = (p.ch - k) & 7u; k == 8 || p.clip_ts[i] + 3u <= t) return p.clip_v[i];
}

// ---- a run ----
// The Q pipe. A block works on a copy, which the compiler keeps in registers.
struct Q {
    V now{}, next{};
    V pending{};  // all ones if `next` waits, else zero
    u32 ready = 0;
};
P3_VEC void flush_q(Q& q) noexcept {
    q.now = (q.next & q.pending) | (q.now & ~q.pending);
    q.pending = V{};
}
P3_VEC void set_q(Q& q, V v, u32 ready) noexcept {
    q.next = v;
    q.ready = ready;
    q.pending = splat(~0u);
}
// What one block hands to the next. Q and I are vectors here: from the state they would cross to the vector registers
// at every use, which the Xenon does through memory.
struct Ctx {
    Q qs;
    V i{};
    u32 t = 0, pw = 0, pv = 0;
    bool pl = false;
    u64 steps = 0, limit = 0;
    unsigned host_csr = 0;
    AotResult res{};
    V mlv{};  // the last result that sets flags, and its lanes: `leave` makes the flags of it
    u32 mld = 0;
    bool wm = false;
};
// The tests stop programs in the middle and compare every register then, also those nothing reads any more.
P3_VEC bool limited(const Ctx& c) noexcept { return kExact && c.limit <= 4'000; }
template <u32 D>
P3_VEC V blend_all(const Ctx& c, V old, V now) noexcept { return limited(c) ? blend<D>(old, now) : now; }  // for lanes nothing reads
static u32 g_runs;
inline void Backoff::failed(const Ctx& c) noexcept {
    ++p3fes360::g_vu1_undone;
    if constexpr (kAlwaysFast) return;
    const bool soon = run == g_runs && c.steps - at < 512u * (level + 1u);
    level = soon ? (level < 32u ? level * 2u + 1u : level) : 0;
    left = level;
    p3fes360::g_vu1_careful += level + 1;
    run = g_runs;
    at = c.steps;
}
inline constexpr u32 kExit = 0xFFFFu;  // a block's result when the run is over

P3_VEC bool canonical_zero_regs(const VU1State& s) noexcept {
    return s.vf[0][0] == 0u && s.vf[0][1] == 0u && s.vf[0][2] == 0u && s.vf[0][3] == fp::kOne && s.vi[0] == 0u;
}
inline void enter(const VU1State& s, Ctx& c) noexcept {
    ++g_runs;
    c.qs = {splat(s.q), splat(s.pipe.q_value), s.pipe.q_pending ? splat(~0u) : V{}, s.pipe.q_ready};
    c.i = splat(s.i);
}
// Every lane's magnitude within [2^-100, 2^100].
P3_VEC bool moderate(V x) noexcept {
    return !any((x & kAbsV()) - 0x0D800000u > splat(0x71800000u - 0x0D800000u));
}
template <int A, int B>
P3_VEC void div_q(VU1State& s, Q& q, u32 t, V fs, V ft, u32 delay) noexcept {
    flush_q(q);
    s.status &= ~0x30u;
    const V a = bc<A>(fs), b = bc<B>(ft);
    if (kExact || __builtin_expect(!moderate(b) || out_of_range(a), 0)) {
        set_q(q, q_again(s, false, a, b), t + delay);
        return;
    }
#if defined(__ALTIVEC__)
    const F4 one = p3fes360::vec::splat(1.0f);
    const auto madd = [](F4 x, F4 y, F4 z) { return (F4)vec_madd((__vector float)x, (__vector float)y, (__vector float)z); };
    const auto nmsub = [](F4 x, F4 y, F4 z) { return (F4)vec_nmsub((__vector float)x, (__vector float)y, (__vector float)z); };
    F4 inv = (F4)vec_re((__vector float)b);
    inv = madd(nmsub(F(b), inv, one), inv, inv);
    inv = madd(nmsub(F(b), inv, one), inv, inv);
    const F4 guess = F(a) * inv;
    const V r = (V)madd(nmsub(F(b), guess, F(a)), inv, guess);
#else
    const V r = (V)(F(vflush(a)) / F(b));
#endif
    set_q(q, __builtin_expect(out_of_range(r), 0) ? q_again(s, false, a, b) : r, t + delay);
}
// In a fast block: what is no ordinary division is left to the careful one.
template <int A, int B, int N, int W, bool K>
P3_VEC void div_q(Guard<false, N, W, K>&, VU1State& s, Q& q, u32 t, V fs, V ft, u32 delay) noexcept { div_q<A, B>(s, q, t, fs, ft, delay); }
P3_VEC V immoderate(V x) noexcept { return (V)((x & kAbsV()) - 0x0D800000u > splat(0x71800000u - 0x0D800000u)); }
#if defined(__ALTIVEC__)
P3_VEC F4 fma(F4 x, F4 y, F4 z) noexcept { return (F4)vec_madd((__vector float)x, (__vector float)y, (__vector float)z); }
P3_VEC F4 fnms(F4 x, F4 y, F4 z) noexcept { return (F4)vec_nmsub((__vector float)x, (__vector float)y, (__vector float)z); }
#endif
template <int A, int B, int N, int W, bool K>
P3_VEC void div_q(Guard<true, N, W, K>& g, VU1State& s, Q& q, u32 t, V fs, V ft, u32 delay) noexcept {
    if constexpr (kExact) return div_q<A, B>(s, q, t, fs, ft, delay);
    flush_q(q);
    s.status &= ~0x30u;
    const V a = bc<A>(fs), b = bc<B>(ft);
#if defined(__ALTIVEC__)
    const F4 one = p3fes360::vec::splat(1.0f);
    F4 inv = (F4)vec_re((__vector float)b);
    inv = fma(fnms(F(b), inv, one), inv, inv);
    inv = fma(fnms(F(b), inv, one), inv, inv);
    const F4 guess = F(a) * inv;
    const V r = (V)fma(fnms(F(b), guess, F(a)), inv, guess);
#else
    const V r = (V)(F(vflush(a)) / F(b));
#endif
    g.see((a & kAbsV()) | immoderate(b));
    g.see(r & kAbsV());
    set_q(q, r, t + delay);
}
template <int A, int B>
P3_VEC void rsqrt_q(VU1State& s, Q& q, u32 t, V fs, V ft, u32 delay) noexcept {
    flush_q(q);
    s.status &= ~0x30u;
#if defined(__ALTIVEC__)
    if (const V a = bc<A>(fs), b = bc<B>(ft); !kExact && __builtin_expect(moderate(b) && !any((I4)b < 0) && !out_of_range(a), 1)) {
        const auto madd = [](F4 x, F4 y, F4 z) { return (F4)vec_madd((__vector float)x, (__vector float)y, (__vector float)z); };
        const auto nmsub = [](F4 x, F4 y, F4 z) { return (F4)vec_nmsub((__vector float)x, (__vector float)y, (__vector float)z); };
        const F4 one = p3fes360::vec::splat(1.0f), half = p3fes360::vec::splat(0.5f);
        F4 y = (F4)vec_rsqrte((__vector float)b);
        for (int k = 0; k < 2; ++k) y = madd(nmsub(F(b), y * y, one), y * half, y);
        const V r = (V)(F(a) * y);
        if (!out_of_range(r)) {
            set_q(q, r, t + delay);
            return;
        }
    }
#endif
    set_q(q, q_again(s, true, bc<A>(fs), bc<B>(ft)), t + delay);
}
template <int A, int B, int N, int W, bool K>
P3_VEC void rsqrt_q(Guard<false, N, W, K>&, VU1State& s, Q& q, u32 t, V fs, V ft, u32 delay) noexcept { rsqrt_q<A, B>(s, q, t, fs, ft, delay); }
template <int A, int B, int N, int W, bool K>
P3_VEC void rsqrt_q([[maybe_unused]] Guard<true, N, W, K>& g, VU1State& s, Q& q, u32 t, V fs, V ft, u32 delay) noexcept {
#if defined(__ALTIVEC__)
    if constexpr (!kExact) {
        flush_q(q);
        s.status &= ~0x30u;
        const V a = bc<A>(fs), b = bc<B>(ft);
        const F4 one = p3fes360::vec::splat(1.0f), half = p3fes360::vec::splat(0.5f);
        F4 y = (F4)vec_rsqrte((__vector float)b);
        for (int k = 0; k < 2; ++k) y = fma(fnms(F(b), y * y, one), y * half, y);
        const V r = (V)(F(a) * y);
        g.see((a & kAbsV()) | immoderate(b) | (V)((I4)b < 0));
        g.see(r & kAbsV());
        set_q(q, r, t + delay);
        return;
    }
#endif
    rsqrt_q<A, B>(s, q, t, fs, ft, delay);
}
static __attribute__((noinline, unused)) void ercpr(VU1State& s, unsigned host_csr, u32 x) noexcept {
    const CsrHost h(host_csr);
    const float v = u2f(x);
    s.p = f2u(v != 0.0f ? 1.0f / v : 3.4e38f);
}
static __attribute__((noinline, unused)) void xgkick(AotHost& host, unsigned host_csr, u32 address) {
    const CsrHost h(host_csr);
    host.xgkick(address);
}

// The state as the interpreter's step() leaves it between two pairs. The previous pair's lower op wrote vi `pw` (0:
// none), which held `pv`; a branch reads the old value if `pl`.
inline void leave(VU1State& s, const Ctx& c, u32 pc, u32 npc, u32 t, u32 pw, u32 pv, bool pl) noexcept {
    s.q = c.qs.now[0];
    s.pipe.q_value = c.qs.next[0];
    s.pipe.q_ready = c.qs.ready;
    s.pipe.q_pending = c.qs.pending[0] != 0;
    if (c.wm) {
        s.mac = mac_of(c.mlv, c.mld);
        const u32 low = status_low(s.mac);
        s.status = (s.status & 0xFF0u) | low | (low << 6);
    }
    s.pipe.t = t;
    s.pc = pc & kMicroMask;
    s.npc = npc & kMicroMask;
    std::memcpy(s.vi_before, s.vi, sizeof s.vi);
    if (pw) s.vi_before[pw] = static_cast<u16>(pv);
    s.vi_delay_live = pl;
}
// The interpreter goes on from here.
static __attribute__((noinline, unused)) AotResult bail(VU1State& s, const Ctx& c, u32 pc, u32 npc, u32 t, u32 pw, u32 pv, bool pl, bool ending,
                                                u64 steps) noexcept {
    if (!steps) return {};  // the state start() made
    leave(s, c, pc, npc, t, pw, pv, pl);
    s.ending = ending;
    s.running = true;
    return {false, steps};
}
// The pair after the one with E has run.
static __attribute__((noinline, unused)) AotResult finish(VU1State& s, Ctx& c, u32 pc, u32 npc, u32 t, u32 pw, u32 pv, bool pl, u64 steps) noexcept {
    flush_q(c.qs);
    leave(s, c, pc, npc, t, pw, pv, pl);
    s.tpc = s.pc;
    s.running = s.ending = false;
    return {true, steps};
}

} // namespace p3fes::vu1::aot

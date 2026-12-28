// The arithmetic of VU0's macro mode, the game's matrices and vectors, for VMX: the same bits as the decomp's vu0.h, which
// works lane by lane with integers. A product or a sum is rounded to nearest and its error, which floats hold exactly, says
// whether that went past the truncated value. What lies near the ends of a float's range goes the decomp's way.
//
// The MAC and STATUS flags are not kept: the game reads only Q back (CFC2 of vi22).
#include "p3fes/ee/vu0.h"
#include "p3fes_recomp_rt.h"
#include "vec.h"

namespace p3fes::rt {

namespace vu0 = ::p3fes::ee::vu0;

namespace {

using namespace ::p3fes360::vec;
using V = U4;
enum class Op { Add, Mul, Madd };

#if defined(__ALTIVEC__)
P3_VEC V all(u32 x) { return V{x, x, x, x}; }
P3_VEC F4 fused(V a, V b, V c) { return (F4)vec_madd((__vector float)a, (__vector float)b, (__vector float)c); }  // a b + c

// x with its magnitude one unit less where `less`. Lanes are all ones or all zeros.
P3_VEC V step(F4 x, I4 less) { return (V)x + (V)less; }

P3_VEC V product(V a, V b, I4& odd) {
    const V sign = all(0x80000000u), exponent = all(0x7F800000u), negative_zero = sign;
    const F4 p = fused(a, b, negative_zero);
    const F4 over = (F4)vec_nmsub((__vector float)a, (__vector float)b, (__vector float)p);  // p - a b
    const V e = (V)p & exponent;
    const I4 none = (I4)((a & exponent) == 0u) | (I4)((b & exponent) == 0u);
    odd |= (I4)(e == exponent) | ((I4)(e < all(40u << 23)) & ~none);
    const V r = step(p, (F4)((V)over ^ ((V)p & sign)) > F4{});
    return (r & ~(V)none) | ((a ^ b) & sign & (V)none);  // a denormal is a zero
}

// The decomp keeps one bit below the larger operand's last and drops what the smaller has under it.
P3_VEC V sum(V a, V b, I4& odd) {
    const V sign = all(0x80000000u), exponent = all(0x7F800000u);
    const V am = a & ~sign, bm = b & ~sign;
    const V swap = (V)(bm > am);
    const V large = (a & ~swap) | (b & swap), small = (b & ~swap) | (a & swap);
    const V apart = ((large & exponent) >> 23) - ((small & exponent) >> 23);
    const V drop = apart + (V)(apart != 0u);  // one less, but no less than 0
    const V kept = small & ((all(~0u) << (drop & 31u)) | sign) & ((V)((apart < 25u) & ((small & exponent) != 0u)) | sign);
    const F4 s = (F4)large + (F4)kept;
    const F4 left = (F4)kept - (s - (F4)large);  // the exact sum less s
    const V le = large & exponent;
    odd |= (I4)(((V)s & exponent) == exponent) | ((I4)(le < all(30u << 23)) & (I4)((large & ~sign) != 0u));
    return step(s, (F4)((V)left ^ ((V)s & sign)) < F4{});
}

alignas(16) const u32 kLanes[16][4] = {
#define L(d) {d & 8 ? ~0u : 0u, d & 4 ? ~0u : 0u, d & 2 ? ~0u : 0u, d & 1 ? ~0u : 0u}
    L(0), L(1), L(2), L(3), L(4), L(5), L(6), L(7), L(8), L(9), L(10), L(11), L(12), L(13), L(14), L(15)
#undef L
};

P3_VEC V get(const u32 (&r)[4]) { return *reinterpret_cast<const V*>(r); }
P3_VEC V all_of(const u32& x) {  // from memory: the processor has no way from its integer registers
    const V v = (V)vec_lde(0, &x);
    return (V)vec_perm((__vector unsigned)v, (__vector unsigned)v, (__vector unsigned char)vec_splat((__vector unsigned)vec_lvsl(0, &x), 0));
}

// false: a lane wants the decomp's arithmetic, and nothing was written.
template <Op op, bool Minus>
P3_VEC bool run(const VU0State& v, unsigned dest, u32 (&to)[4], V a, V b) {
    I4 odd = {};
    V r;
    const V flip = Minus ? all(0x80000000u) : V{};
    if constexpr (op == Op::Add) r = sum(a, b ^ flip, odd);
    else r = product(a, b, odd);
    if constexpr (op == Op::Madd) r = sum(get(v.acc), r ^ flip, odd);
    const V lanes = get(kLanes[dest & 15u]);
    if (__builtin_expect(vec_any_ne((__vector unsigned)((V)odd & lanes), (__vector unsigned)V{}), 0)) return false;
    V& d = *reinterpret_cast<V*>(to);
    d = (d & ~lanes) | (r & lanes);
    return true;
}
#else
P3_VEC int get(const u32 (&)[4]) { return 0; }
P3_VEC int all_of(const u32&) { return 0; }
template <Op, bool>
P3_VEC bool run(const VU0State&, unsigned, u32 (&)[4], int, int) { return false; }
#endif

} // namespace

#define THREE(name, op, minus, decomp)                                                                                          \
    void name(EEContext& ctx, unsigned dest, Reg fd, Reg fs, Reg ft) {                                                         \
        VU0State& v = ctx.vu0;                                                                                                 \
        if (fd && !run<op, minus>(v, dest, v.vf[fd], get(v.vf[fs]), get(v.vf[ft]))) vu0::decomp(v, dest, fd, fs, ft);           \
    }                                                                                                                          \
    void name##_bc(EEContext& ctx, unsigned dest, Reg fd, Reg fs, Reg ft, unsigned bc) {                                       \
        VU0State& v = ctx.vu0;                                                                                                 \
        if (fd && !run<op, minus>(v, dest, v.vf[fd], get(v.vf[fs]), all_of(v.vf[ft][bc & 3u]))) vu0::decomp##_bc(v, dest, fd, fs, ft, bc); \
    }
#define TO_ACC(name, op, minus, decomp)                                                                                        \
    void name(EEContext& ctx, unsigned dest, Reg fs, Reg ft) {                                                                 \
        VU0State& v = ctx.vu0;                                                                                                 \
        if (!run<op, minus>(v, dest, v.acc, get(v.vf[fs]), get(v.vf[ft]))) vu0::decomp(v, dest, fs, ft);                       \
    }                                                                                                                          \
    void name##_bc(EEContext& ctx, unsigned dest, Reg fs, Reg ft, unsigned bc) {                                               \
        VU0State& v = ctx.vu0;                                                                                                 \
        if (!run<op, minus>(v, dest, v.acc, get(v.vf[fs]), all_of(v.vf[ft][bc & 3u]))) vu0::decomp##_bc(v, dest, fs, ft, bc);  \
    }
#define WITH(name, op, reg, decomp)                                                                                            \
    void name(EEContext& ctx, unsigned dest, Reg fd, Reg fs) {                                                                 \
        VU0State& v = ctx.vu0;                                                                                                 \
        if (fd && !run<op, false>(v, dest, v.vf[fd], get(v.vf[fs]), all_of(v.reg))) vu0::decomp(v, dest, fd, fs);              \
    }

THREE(vadd, Op::Add, false, add)
THREE(vsub, Op::Add, true, sub)
THREE(vmul, Op::Mul, false, mul)
THREE(vmadd, Op::Madd, false, madd)
THREE(vmsub, Op::Madd, true, msub)
TO_ACC(vadda, Op::Add, false, adda)
TO_ACC(vmula, Op::Mul, false, mula)
TO_ACC(vmadda, Op::Madd, false, madda)
TO_ACC(vmsuba, Op::Madd, true, msuba)
WITH(vaddi, Op::Add, i, add_i)
WITH(vmuli, Op::Mul, i, mul_i)
WITH(vmulq, Op::Mul, q, mul_q)

// The halves of an outer product: x, y and z of fs.yzx by ft.zxy.
void vopmula(EEContext& ctx, unsigned, Reg fs, Reg ft) {
    VU0State& v = ctx.vu0;
#if defined(__ALTIVEC__)
    const V s = get(v.vf[fs]), t = get(v.vf[ft]);
    if (run<Op::Mul, false>(v, 14, v.acc, __builtin_shufflevector(s, s, 1, 2, 0, 3), __builtin_shufflevector(t, t, 2, 0, 1, 3))) return;
#endif
    vu0::opmula(v, fs, ft);
}
void vopmsub(EEContext& ctx, unsigned, Reg fd, Reg fs, Reg ft) {
    VU0State& v = ctx.vu0;
    if (!fd) return;
#if defined(__ALTIVEC__)
    const V s = get(v.vf[fs]), t = get(v.vf[ft]);
    if (run<Op::Madd, true>(v, 14, v.vf[fd], __builtin_shufflevector(s, s, 1, 2, 0, 3), __builtin_shufflevector(t, t, 2, 0, 1, 3))) return;
#endif
    vu0::opmsub(v, fd, fs, ft);
}

} // namespace p3fes::rt

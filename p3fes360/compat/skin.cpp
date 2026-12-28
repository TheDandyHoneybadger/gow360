// The bones of a skinned model, each a product of two or three matrices: _rpSkinMatrixUpdating's inner step, which the
// game does in VU0's macro mode and which took a fifth of its time in a scene. The matrices only go to VU1 to be drawn,
// so here a product and a sum are each rounded to nearest, where the PS2 truncates: the last bits may differ, though the
// same on every machine this builds for.
#include "p3fes360/skin.h"

#include "p3fes/ee_memory.h"
#include "vec.h"

namespace p3fes360 {

namespace {

using namespace vec;

P3_VEC U4 load(const std::uint8_t* p) {
    const U16 v = load16(p);
    if constexpr (__BYTE_ORDER__ != __ORDER_BIG_ENDIAN__) return (U4)v;
    return (U4)__builtin_shufflevector(v, v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}
P3_VEC void store(std::uint8_t* p, F4 x) {
    U16 v = (U16)x;
    if constexpr (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__) v = __builtin_shufflevector(v, v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    store16(p, v);
}
// Lanes that are neither zero nor of a magnitude within 2^-50 to 2^50. Beyond, a product or what is left of a difference
// may leave the range of ordinary floats, where the PS2's and these part ways.
P3_VEC I4 odd(U4 x) {
    const U4 m = x & 0x7FFFFFFFu;
    return (I4)((m - 0x26800000u) > 0x32000000u) & (I4)(m != 0u);
}
P3_VEC F4 times(F4 a, F4 b) {
#if defined(__ALTIVEC__)
    const U4 minus_zero = {0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u};
    return (F4)vec_madd((__vector float)a, (__vector float)b, (__vector float)minus_zero);
#else
    return a * b;
#endif
}
struct Matrix {
    F4 c[4];
};
// a (columns) times m, whose last column is a point's; `acc` is what VU0's accumulator holds after.
P3_VEC Matrix product(const Matrix& a, const Matrix& m, F4& acc) {
    Matrix r;
    for (int j = 0; j < 4; ++j) {
        const F4 x = m.c[j];
        const F4 s = times(a.c[0], __builtin_shufflevector(x, x, 0, 0, 0, 0)) + times(a.c[1], __builtin_shufflevector(x, x, 1, 1, 1, 1));
        const F4 t = times(a.c[2], __builtin_shufflevector(x, x, 2, 2, 2, 2));
        acc = j == 3 ? s + t : s;
        r.c[j] = j == 3 ? acc + a.c[3] : s + t;
    }
    return r;
}

} // namespace

bool skin_step(p3fes::EEContext& ctx, std::uint32_t bone, std::uint32_t inverse, std::uint32_t out, bool to_world) {
    // Not where one matrix runs into the end of RAM, nor where the result covers what is read.
    if ((bone | inverse | out) & 15u) return false;
    std::uint8_t *const b = ctx.memory->fast_ptr(bone, 16), *const i = ctx.memory->fast_ptr(inverse, 16), *const o = ctx.memory->fast_ptr(out, 16);
    if (!b || !i || !o || ctx.memory->fast_ptr(bone + 48, 16) != b + 48 || ctx.memory->fast_ptr(inverse + 48, 16) != i + 48 ||
        ctx.memory->fast_ptr(out + 48, 16) != o + 48)
        return false;
    U4 m[8], w[4] = {};
    I4 bad = {};
    for (int k = 0; k < 4; ++k) m[k] = load(b + k * 16), m[k + 4] = load(i + k * 16), bad |= odd(m[k]) | odd(m[k + 4]);
    if (to_world)
        for (int k = 0; k < 4; ++k) std::memcpy(&w[k], ctx.vu0.vf[13 + k], 16), bad |= odd(w[k]);
    const auto matrix = [](const U4* c) { return Matrix{{(F4)c[0], (F4)c[1], (F4)c[2], (F4)c[3]}}; };
    F4 acc = {};
    const Matrix local = product(matrix(m + 4), matrix(m), acc);
    Matrix r = local;
    if (to_world) {
        for (const F4& c : local.c) bad |= odd((U4)c);
        r = product(matrix(w), local, acc);
    }
#if defined(__ALTIVEC__)
    if (vec_any_ne((__vector signed int)bad, (__vector signed int)I4{})) return false;
#else
    if (bad[0] | bad[1] | bad[2] | bad[3]) return false;
#endif
    // The registers, as the game's instructions leave them.
    for (int k = 0; k < 4; ++k) {
        std::memcpy(ctx.vu0.vf[1 + k], to_world ? (const void*)&r.c[k] : &m[k], 16);
        std::memcpy(ctx.vu0.vf[5 + k], &m[4 + k], 16);
        std::memcpy(ctx.vu0.vf[9 + k], &local.c[k], 16);
        store(o + k * 16, r.c[k]);
    }
    std::memcpy(ctx.vu0.acc, &acc, 16);
    return true;
}

} // namespace p3fes360

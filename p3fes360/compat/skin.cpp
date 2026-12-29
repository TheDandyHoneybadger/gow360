// The bones of a skinned model, each a product of two or three matrices: _rpSkinMatrixUpdating's inner step, which the
// game does in VU0's macro mode and which took a fifth of its time in a scene. The matrices only go to VU1 to be drawn,
// so here they are rounded to nearest, where the PS2 truncates: the last bits may differ, though the same on every machine
// this builds for.
#include "p3fes360/skin.h"

#include "p3fes/ee_memory.h"
#include "vec.h"

#include <cmath>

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
P3_VEC F4 madd(F4 a, F4 b, F4 c) {  // a * b + c, rounded once
#if defined(__ALTIVEC__)
    return (F4)vec_madd((__vector float)a, (__vector float)b, (__vector float)c);
#else
    F4 r = {};
    for (int i = 0; i < 4; ++i) r[i] = std::fma(a[i], b[i], c[i]);  // slow, and right: this build is for tests
    return r;
#endif
}
// The first of the words there, in every lane.
P3_VEC F4 every(U4 v) { return (F4)__builtin_shufflevector(v, v, 0, 0, 0, 0); }
struct Matrix {
    F4 c[4];
};
// a (columns) times m, whose last column is a point's; `acc` is what VU0's accumulator holds after.
P3_VEC Matrix product(const Matrix& a, const Matrix& m, F4& acc) {
    Matrix r;
    for (int j = 0; j < 4; ++j) {
        const F4 x = m.c[j];
        const F4 s = madd(a.c[1], __builtin_shufflevector(x, x, 1, 1, 1, 1), times(a.c[0], __builtin_shufflevector(x, x, 0, 0, 0, 0)));
        const F4 t = madd(a.c[2], __builtin_shufflevector(x, x, 2, 2, 2, 2), s);
        acc = j == 3 ? t : s;
        r.c[j] = j == 3 ? t + a.c[3] : t;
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

std::uint32_t skin_bones(p3fes::EEContext& ctx, std::uint32_t bone, std::uint32_t inverse, std::uint32_t out, std::uint32_t end, bool to_world) {
    const std::uint32_t bytes = end - out;
    if (((bone | inverse | out | end) & 15u) || (bytes & 63u) || bytes < 128 || bytes > 256 * 64) return 0;
    const std::uint8_t *b = ctx.memory->ram_ptr(bone, bytes), *i = ctx.memory->ram_ptr(inverse, bytes);
    std::uint8_t* o = ctx.memory->ram_ptr(out, bytes);
    if (!b || !i || !o || (o < b + bytes && b < o + bytes) || (o < i + bytes && i < o + bytes)) return 0;
    U4 w[4] = {};
    if (to_world) {
        I4 bad = {};
        for (int k = 0; k < 4; ++k) std::memcpy(&w[k], ctx.vu0.vf[13 + k], 16), bad |= odd(w[k]);
        if (any((U4)bad)) return 0;
    }
    const auto matrix = [](const U4* c) { return Matrix{{(F4)c[0], (F4)c[1], (F4)c[2], (F4)c[3]}}; };
    const Matrix world = matrix(w);
    const std::uint32_t most = bytes / 64 - 1;
    for (std::uint32_t n = 0; n < most; ++n, b += 64, i += 64, o += 64) {
        U4 m[8];
        I4 bad = {};
        for (int k = 0; k < 4; ++k) m[k] = load(b + k * 16), m[k + 4] = load(i + k * 16), bad |= odd(m[k]) | odd(m[k + 4]);
        F4 acc;
        Matrix r = product(matrix(m + 4), matrix(m), acc);
        if (to_world) {
            for (const F4& c : r.c) bad |= odd((U4)c);
            r = product(world, r, acc);
        }
        if (any((U4)bad)) return n;
        for (int k = 0; k < 4; ++k) store(o + k * 16, r.c[k]);
    }
    return most;
}

bool matrix_product(p3fes::EEContext& ctx, std::uint32_t dst, std::uint32_t a, std::uint32_t b) {
    if ((dst | a | b) & 15u) return false;
    std::uint8_t *const pa = ctx.memory->fast_ptr(a, 16), *const pb = ctx.memory->fast_ptr(b, 16), *const o = ctx.memory->fast_ptr(dst, 16);
    if (!pa || !pb || !o || ctx.memory->fast_ptr(a + 48, 16) != pa + 48 || ctx.memory->fast_ptr(b + 48, 16) != pb + 48 || ctx.memory->fast_ptr(dst + 48, 16) != o + 48) return false;
    // The last lane is no number: the flags, or whatever is there. What VU0 held in it stays, and is stored.
    const U4 xyz = {~0u, ~0u, ~0u, 0};
    U4 m[8], w[4], acc_w;
    I4 bad = {};
    for (int k = 0; k < 4; ++k) {
        m[k] = load(pa + k * 16), m[k + 4] = load(pb + k * 16);
        bad |= odd(m[k] & xyz) | odd(m[k + 4] & xyz);
        std::memcpy(&w[k], ctx.vu0.vf[9 + k], 16);
    }
    if (any((U4)bad)) return false;
    std::memcpy(&acc_w, ctx.vu0.acc, 16);
    const auto matrix = [&](const U4* c) { return Matrix{{(F4)(c[0] & xyz), (F4)(c[1] & xyz), (F4)(c[2] & xyz), (F4)(c[3] & xyz)}}; };
    F4 acc = {};
    const Matrix r = product(matrix(m + 4), matrix(m), acc);
    for (int k = 0; k < 4; ++k) {
        const U4 row = ((U4)r.c[k] & xyz) | (w[k] & ~xyz);
        std::memcpy(ctx.vu0.vf[1 + k], &m[k], 16);
        std::memcpy(ctx.vu0.vf[5 + k], &m[4 + k], 16);
        std::memcpy(ctx.vu0.vf[9 + k], &row, 16);
        store(o + k * 16, (F4)(k ? row : ((U4)r.c[k] & xyz) | (m[0] & m[4] & ~xyz)));
    }
    acc_w = ((U4)acc & xyz) | (acc_w & ~xyz);
    std::memcpy(ctx.vu0.acc, &acc_w, 16);
    return true;
}

namespace {
P3_VEC U16 to_memory(U4 x) {
    const U16 v = (U16)x;
    if constexpr (__BYTE_ORDER__ != __ORDER_BIG_ENDIAN__) return v;
    return __builtin_shufflevector(v, v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

// Every lane of `t` is the second frame's share, of `least` the cosine up to which turns are mixed evenly.
P3_VEC bool mix(p3fes::EEMemory& m, std::uint32_t out, std::uint32_t a, std::uint32_t b, F4 t, F4 least) {
    // Four numbers of the turn at +8, three of the place at +24 and three of the size at +36.
    constexpr std::uint32_t kAll = 40;
    if ((out | a | b) & 3u) return false;
    std::uint8_t *const o = m.ram_ptr(out + 8, kAll), *const pa = m.ram_ptr(a + 8, kAll), *const pb = m.ram_ptr(b + 8, kAll);
    if (!o || !pa || !pb) return false;
    const U4 a0 = load(pa), a1 = load(pa + 16), a2 = load(pa + 24), b0 = load(pb), b1 = load(pb + 16), b2 = load(pb + 24);
    if (any((U4)(odd(a0) | odd(a1) | odd(a2) | odd(b0) | odd(b1) | odd(b2)))) return false;
    const F4 p = times((F4)a0, (F4)b0), half = p + __builtin_shufflevector(p, p, 2, 3, 0, 1), dot = half + __builtin_shufflevector(half, half, 1, 0, 3, 2);
    const U4 against = (U4)(dot < F4{}) & 0x80000000u;  // the other way round is the same turn, and nearer
    if (any((U4)((F4)((U4)dot ^ against) < least))) return false;
    const U4 near = b0 ^ against;
    if (any(against)) store_words(pb, to_memory(near));
    store_words(o, to_memory((U4)(times(splat(1) - t, (F4)a0) + times(t, (F4)near))));
    store_words(o + 16, to_memory((U4)((F4)a1 + times(t, (F4)b1 - (F4)a1))));
    store_words<2>(o + 24, to_memory((U4)((F4)a2 + times(t, (F4)b2 - (F4)a2))));
    return true;
}
// The two numbers `mix` is given; false if it cannot take them.
P3_VEC bool shares(p3fes::EEContext& ctx, std::uint32_t limit, F4& t, F4& least) {
    const std::uint8_t* const l = limit & 3u ? nullptr : ctx.memory->ram_ptr(limit, 16);
    if (!l) return false;
    t = every((U4)load16(reinterpret_cast<const std::uint8_t*>(&ctx.fpr[12]))), least = every(load(l));
    return !any((U4)(odd((U4)t) | odd((U4)least)));
}
} // namespace

bool frame_mix(p3fes::EEContext& ctx, std::uint32_t out, std::uint32_t a, std::uint32_t b, std::uint32_t limit) {
    F4 t, least;
    return shares(ctx, limit, t, least) && mix(*ctx.memory, out, a, b, t, least);
}

std::uint32_t frame_mixes(p3fes::EEContext& ctx, std::uint32_t frame, std::uint32_t size, std::uint32_t count, std::uint32_t limit) {
    F4 t, least;
    if (count - 2 > 1000 || !shares(ctx, limit, t, least)) return 0;
    for (std::uint32_t n = 0; n + 1 < count; ++n, frame += size)
        if (!mix(*ctx.memory, frame, ctx.memory->read<std::uint32_t>(frame), ctx.memory->read<std::uint32_t>(frame + 4), t, least)) return n;
    return count - 1;
}

bool matrix_copy(p3fes::EEContext& ctx, std::uint32_t to, std::uint32_t from) {
    if ((to | from) & 15u) return false;
    std::uint8_t *const t = ctx.memory->fast_ptr(to, 16), *const f = ctx.memory->fast_ptr(from, 16);
    if (!t || !f || ctx.memory->fast_ptr(to + 48, 16) != t + 48 || ctx.memory->fast_ptr(from + 48, 16) != f + 48 || (t < f + 64 && f < t + 64)) return false;
    copy(t, f, 64);
    return true;
}

} // namespace p3fes360

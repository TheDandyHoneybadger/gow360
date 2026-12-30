// The bones of a skinned model, each a product of two or three matrices: _rpSkinMatrixUpdating's inner step, which the
// game does in VU0's macro mode and which took a fifth of its time in a scene. The matrices only go to VU1 to be drawn,
// so here they are rounded to nearest, where the PS2 truncates: the last bits may differ, though the same on every machine
// this builds for.
#include "p3fes360/skin.h"

#include "p3fes/ee_memory.h"
#include "vec.h"

#include <cmath>

namespace p3fes360 {

SkinCounts g_skin;

namespace {

using namespace vec;

P3_VEC U4 splat_bits(std::uint32_t x) { return U4{x, x, x, x}; }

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
constexpr U4 kXyz = {~0u, ~0u, ~0u, 0};
constexpr U4 kMost = {0x4C800000u, 0x4C800000u, 0x4C800000u, 0x58800000u};  // 2^26, and 2^50 in the lane nothing is multiplied by
// The numbers a product takes: those below 2^-50 are zero, as the PS2 has the smallest of them (the flags in a matrix's
// fourth word among them). What is lost of a result is under 2^-23. `bad` where one is above `most`.
P3_VEC F4 usual(U4 x, U4 most, I4& bad) {
    const U4 m = x & 0x7FFFFFFFu;
    bad |= (I4)(m > most);
    return (F4)(x & (U4)(m >= 0x26800000u));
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

namespace {
P3_VEC Matrix usual(const U4* c, U4 lanes, I4& bad) {
    Matrix r;
    for (int k = 0; k < 4; ++k) r.c[k] = usual(c[k] & lanes, kMost, bad);
    return r;
}
P3_VEC Matrix registers(const std::uint32_t (&vf)[4][4], I4& bad) {
    U4 w[4];
    std::memcpy(w, vf, 64);
    return usual(w, ~U4{}, bad);
}
// What a bone's matrix is a product of: `m` its own, `inverse`, and `world`. `local` is that of the first two.
P3_VEC Matrix bone_matrix(const U4* m, const U4* inverse, const Matrix* world, Matrix& local, F4& acc, I4& bad) {
    local = product(usual(inverse, ~U4{}, bad), usual(m, kXyz, bad), acc);
    if (!world) return local;
    U4 l[4];
    for (int k = 0; k < 4; ++k) l[k] = (U4)local.c[k];
    return product(*world, usual(l, kXyz, bad), acc);
}
} // namespace

bool skin_step(p3fes::EEContext& ctx, std::uint32_t bone, std::uint32_t inverse, std::uint32_t out, bool to_world) {
    // Not where one matrix runs into the end of RAM, nor where the result covers what is read.
    if ((bone | inverse | out) & 15u) return false;
    std::uint8_t *const b = ctx.memory->fast_ptr(bone, 16), *const i = ctx.memory->fast_ptr(inverse, 16), *const o = ctx.memory->fast_ptr(out, 16);
    if (!b || !i || !o || ctx.memory->fast_ptr(bone + 48, 16) != b + 48 || ctx.memory->fast_ptr(inverse + 48, 16) != i + 48 ||
        ctx.memory->fast_ptr(out + 48, 16) != o + 48)
        return false;
    U4 m[8];
    for (int k = 0; k < 4; ++k) m[k] = load(b + k * 16), m[k + 4] = load(i + k * 16);
    I4 bad = {};
    F4 acc = {};
    Matrix world, local;
    if (to_world) world = registers(reinterpret_cast<const std::uint32_t(&)[4][4]>(ctx.vu0.vf[13]), bad);
    const Matrix r = bone_matrix(m, m + 4, to_world ? &world : nullptr, local, acc, bad);
    if (any((U4)bad)) {
        ++g_skin.bones_left;
        return false;
    }
    ++g_skin.bones;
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
    I4 worse = {};
    Matrix world;
    if (to_world) world = registers(reinterpret_cast<const std::uint32_t(&)[4][4]>(ctx.vu0.vf[13]), worse);
    const std::uint32_t most = bytes / 64 - 1;
    std::uint32_t n = 0;
    for (; n < most; ++n, b += 64, i += 64, o += 64) {
        U4 m[8];
        for (int k = 0; k < 4; ++k) m[k] = load(b + k * 16), m[k + 4] = load(i + k * 16);
        I4 bad = worse;
        F4 acc;
        Matrix local;
        const Matrix r = bone_matrix(m, m + 4, to_world ? &world : nullptr, local, acc, bad);
        if (any((U4)bad)) break;
        for (int k = 0; k < 4; ++k) store(o + k * 16, r.c[k]);
    }
    g_skin.bones += n;
    return n;
}

bool matrix_product(p3fes::EEContext& ctx, std::uint32_t dst, std::uint32_t a, std::uint32_t b) {
    if ((dst | a | b) & 15u) return false;
    std::uint8_t *const pa = ctx.memory->fast_ptr(a, 16), *const pb = ctx.memory->fast_ptr(b, 16), *const o = ctx.memory->fast_ptr(dst, 16);
    if (!pa || !pb || !o || ctx.memory->fast_ptr(a + 48, 16) != pa + 48 || ctx.memory->fast_ptr(b + 48, 16) != pb + 48 || ctx.memory->fast_ptr(dst + 48, 16) != o + 48) return false;
    // The last lane is no number: the flags, or whatever is there. What VU0 held in it stays, and is stored.
    U4 m[8], w[4], acc_w;
    for (int k = 0; k < 4; ++k) {
        m[k] = load(pa + k * 16), m[k + 4] = load(pb + k * 16);
        std::memcpy(&w[k], ctx.vu0.vf[9 + k], 16);
    }
    std::memcpy(&acc_w, ctx.vu0.acc, 16);
    I4 bad = {};
    F4 acc = {};
    const Matrix r = product(usual(m + 4, kXyz, bad), usual(m, kXyz, bad), acc);
    if (any((U4)bad)) return false;
    for (int k = 0; k < 4; ++k) {
        const U4 row = ((U4)r.c[k] & kXyz) | (w[k] & ~kXyz);
        std::memcpy(ctx.vu0.vf[1 + k], &m[k], 16);
        std::memcpy(ctx.vu0.vf[5 + k], &m[4 + k], 16);
        std::memcpy(ctx.vu0.vf[9 + k], &row, 16);
        store(o + k * 16, (F4)(k ? row : ((U4)r.c[k] & kXyz) | (m[0] & m[4] & ~kXyz)));
    }
    acc_w = ((U4)acc & kXyz) | (acc_w & ~kXyz);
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

namespace {
P3_VEC F4 minus(F4 x) { return (F4)((U4)x ^ 0x80000000u); }
P3_VEC F4 choose(U4 where, F4 a, F4 b) { return (F4)(((U4)a & where) | ((U4)b & ~where)); }
template <int Lane>
P3_VEC U4 column(const U4 (&m)[4]) {
    const U4 a = __builtin_shufflevector(m[0], m[1], Lane, Lane + 4, Lane, Lane + 4), b = __builtin_shufflevector(m[2], m[3], Lane, Lane + 4, Lane, Lane + 4);
    return __builtin_shufflevector(a, b, 0, 1, 4, 5);
}
// 1 / sqrt(x), the same on every machine, as the processors' own estimates are not.
P3_VEC F4 over_root(F4 x) {
    F4 y = (F4)(0x5F375A86u - ((U4)x >> 1));
    const F4 half = times(x, splat(-0.5f));
    for (int k = 0; k < 3; ++k) y = times(y, madd(times(half, y), y, splat(1.5f)));
    return y;
}
P3_VEC F4 sine(F4 x) {  // from -pi to pi
    const F4 z = times(x, x);
    F4 r = madd(z, splat(1.58969099521e-10f), splat(-2.50507602534e-08f));
    r = madd(z, r, splat(2.75573137070e-06f));
    r = madd(z, r, splat(-1.98412698298e-04f));
    r = madd(z, r, splat(8.33333333332e-03f));
    r = madd(z, r, splat(-1.66666666666e-01f));
    return madd(times(x, z), r, x);
}
P3_VEC F4 unpacked(U4 h) {  // four numbers of 16 bits: sign, 4 of exponent, 11
    const U4 m = h & 0x7FFFu;
    return (F4)((((m << 12) + 0x38000000u) & (U4)(m != 0u)) | ((h & 0x8000u) << 16));
}
struct Key {
    U4 time;  // its lane 1
    U4 turn, place;
};
template <bool Packed>
P3_VEC Key key(const std::uint8_t* p) {
    const U4 a = load(p), b = load(p + 8);
    if constexpr (!Packed) return {a, b, load(p + 20)};  // the place in lanes 1 to 3
    const U8 h = (U8)b;  // of each word, the later of the two in memory is the upper half
    constexpr bool big = __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__;
    const U8 o = {};
    const U4 q = big ? (U4)__builtin_shufflevector(o, h, 0, 9, 0, 8, 0, 11, 0, 10) : (U4)__builtin_shufflevector(h, o, 0, 8, 1, 8, 2, 8, 3, 8);
    const U4 t = big ? (U4)__builtin_shufflevector(o, h, 0, 9, 0, 13, 0, 12, 0, 15) : (U4)__builtin_shufflevector(h, o, 0, 8, 4, 8, 5, 8, 6, 8);
    return {a, (U4)unpacked(q), (U4)unpacked(t)};
}

// `n` frames, four at the most, of the keys at a and b.
template <bool Packed>
P3_VEC bool four_frames(const std::uint8_t* const* a, std::uint8_t* const* b, std::uint8_t* const* out, unsigned n, F4 time, F4 scale, F4 offset, unsigned& far_ones) {
    const U4 most = splat_bits(0x4C800000u);
    U4 ta[4], tb[4], p[4];
    F4 qa[4], qb[4], va[4], vb[4];
    U4 raw[4];
    I4 bad = {};
    for (unsigned k = 0; k < 4; ++k) {
        const unsigned from = k < n ? k : 0;
        const Key x = key<Packed>(a[from]), y = key<Packed>(b[from]);
        ta[k] = x.time, tb[k] = y.time, raw[k] = y.turn;
        if constexpr (Packed)
            qa[k] = (F4)x.turn, qb[k] = (F4)y.turn, va[k] = (F4)x.place, vb[k] = (F4)y.place;
        else
            qa[k] = usual(x.turn, most, bad), qb[k] = usual(y.turn, most, bad), va[k] = usual(x.place, most, bad), vb[k] = usual(y.place, most, bad);
        p[k] = (U4)times(qa[k], qb[k]);
    }
    const F4 one = splat(1), from = usual(column<1>(ta), most, bad), span = usual(column<1>(tb), most, bad) - from;
    bad |= span < splat(1e-6f);  // of no length, or backwards
    if (any((U4)bad)) return false;
    const F4 root = over_root(span);
    const F4 t = usual((U4)times(times(time - from, root), root), splat_bits(0x40000000u), bad);  // up to 2, the game goes no further than 1
    const F4 dot = ((F4)column<0>(p) + (F4)column<1>(p)) + ((F4)column<2>(p) + (F4)column<3>(p));
    const U4 against = (U4)(dot < F4{}) & 0x80000000u;  // the other way round is the same turn, and nearer
    const F4 x = (F4)((U4)dot ^ against);
    bad |= x > splat(4);
    if (any((U4)bad)) return false;
    F4 sa = one - t, sb = t;
    const U4 far = (U4)(x < (F4)splat_bits(0x3F7FBE77u));  // the game's bound, under which the turn is an even one
    if (any(far)) {
        const F4 rest = choose(far, one - x, one);
        F4 r = madd(x, splat(-0.0012370147f), splat(0.0065809200f));  // acos(x) / sqrt(1 - x), within 3e-8
        r = madd(x, r, splat(-0.0169655202f));
        r = madd(x, r, splat(0.0308082866f));
        r = madd(x, r, splat(-0.0501450368f));
        r = madd(x, r, splat(0.0889741013f));
        r = madd(x, r, splat(-0.2145984944f));
        r = madd(x, r, splat(1.5707963018f));
        const F4 angle = times(times(rest, over_root(rest)), r), over = over_root(times(rest, one + choose(far, x, one)));
        sa = choose(far, times(sine(times(sa, angle)), over), sa);
        sb = choose(far, times(sine(times(sb, angle)), over), sb);
        for (unsigned k = 0; k < n; ++k) far_ones += far[k] & 1u;
    }
    sb = (F4)((U4)sb ^ against);
    const F4 share_a[4] = {__builtin_shufflevector(sa, sa, 0, 0, 0, 0), __builtin_shufflevector(sa, sa, 1, 1, 1, 1), __builtin_shufflevector(sa, sa, 2, 2, 2, 2), __builtin_shufflevector(sa, sa, 3, 3, 3, 3)};
    const F4 share_b[4] = {__builtin_shufflevector(sb, sb, 0, 0, 0, 0), __builtin_shufflevector(sb, sb, 1, 1, 1, 1), __builtin_shufflevector(sb, sb, 2, 2, 2, 2), __builtin_shufflevector(sb, sb, 3, 3, 3, 3)};
    const F4 share[4] = {__builtin_shufflevector(t, t, 0, 0, 0, 0), __builtin_shufflevector(t, t, 1, 1, 1, 1), __builtin_shufflevector(t, t, 2, 2, 2, 2), __builtin_shufflevector(t, t, 3, 3, 3, 3)};
    if constexpr (!Packed)
        if (any(against))  // the game turns the key itself
            for (unsigned k = 0; k < n; ++k)
                if (against[k]) store_words(b[k] + 8, to_memory(raw[k] ^ 0x80000000u));
    for (unsigned k = 0; k < n; ++k) {
        F4 v = madd(share[k], vb[k] - va[k], va[k]);
        if constexpr (Packed) v = madd(v, scale, offset);
        store_words(out[k] + 8, to_memory((U4)madd(share_b[k], qb[k], times(share_a[k], qa[k]))));
        store_words<1>(out[k] + 20, to_memory((U4)v));
    }
    return true;
}

template <bool Packed>
std::uint32_t frames(p3fes::EEContext& ctx, std::uint32_t frame, const std::uint32_t* keys, std::uint32_t size, std::uint32_t count, std::uint32_t custom, std::uint32_t& cycles) {
    constexpr std::uint32_t kKey = Packed ? 24 : 36;
    p3fes::EEMemory& m = *ctx.memory;
    I4 bad = {};
    const F4 time = usual(splat_bits(ctx.fpr[12]), splat_bits(0x4C800000u), bad);
    F4 scale = {}, offset = {};
    if constexpr (Packed) {
        const std::uint8_t* const c = custom & 3u ? nullptr : m.ram_ptr(custom, 24);
        if (!c) return 0;
        const U4 a = load(c), b = load(c + 8);
        const U4 most = splat_bits(0x4C800000u);
        offset = usual(__builtin_shufflevector(a, a, 0, 0, 1, 2), most, bad), scale = usual(__builtin_shufflevector(a, b, 3, 3, 6, 7), most, bad);
    }
    if (any((U4)bad) || (frame & 3u) || (size & 3u)) return 0;
    std::uint32_t done = 0;
    unsigned far = 0;
    while (done < count) {
        const std::uint8_t* a[4];
        std::uint8_t *b[4], *out[4];
        const unsigned n = count - done < 4 ? count - done : 4;
        bool all = true;
        for (unsigned k = 0; k < n; ++k, frame += size) {
            out[k] = m.ram_ptr(frame, 36);
            if (!out[k]) return done;
            const std::uint32_t at_a = keys ? keys[0] : m.read<std::uint32_t>(frame), at_b = keys ? keys[1] : m.read<std::uint32_t>(frame + 4);
            a[k] = m.ram_ptr(at_a, kKey), b[k] = m.ram_ptr(at_b, kKey);
            all &= a[k] && b[k] && ((at_a | at_b) & 3u) == 0;
        }
        if (!all || !four_frames<Packed>(a, b, out, n, time, scale, offset, far)) break;
        done += n;
    }
    cycles = (Packed ? 311 : 78) * done + 160 * far;
    g_skin.keys += done;
    return done;
}
} // namespace

std::uint32_t key_frames(p3fes::EEContext& ctx, std::uint32_t frame, std::uint32_t size, std::uint32_t count, std::uint32_t custom, bool packed, std::uint32_t& cycles) {
    if (count > 1000) return 0;
    return packed ? frames<true>(ctx, frame, nullptr, size, count, custom, cycles) : frames<false>(ctx, frame, nullptr, size, count, custom, cycles);
}

bool key_frame(p3fes::EEContext& ctx, std::uint32_t frame, std::uint32_t a, std::uint32_t b, std::uint32_t custom, bool packed, std::uint32_t& cycles) {
    const std::uint32_t keys[2] = {a, b};
    if (packed ? frames<true>(ctx, frame, keys, 0, 1, custom, cycles) : frames<false>(ctx, frame, keys, 0, 1, custom, cycles)) return true;
    ++g_skin.keys_left;
    return false;
}

bool frame_matrix(p3fes::EEContext& ctx, std::uint32_t to, std::uint32_t frame) {
    std::uint8_t *const o = to & 15u ? nullptr : ctx.memory->fast_ptr(to, 16), *const f = frame & 3u ? nullptr : ctx.memory->ram_ptr(frame, 36);
    if (!o || !f || ctx.memory->fast_ptr(to + 48, 16) != o + 48) return false;
    I4 bad = {};
    const F4 q = usual(load(f + 8), splat_bits(0x41000000u), bad);  // up to 8
    if (any((U4)bad)) return false;
    const U4 place = load(f + 20);
    const F4 twice = q + q, w = __builtin_shufflevector(q, q, 3, 3, 3, 3);
    const F4 squares = times(twice, q);                                                       // xx yy zz
    const F4 mixed = times(twice, __builtin_shufflevector(q, q, 1, 2, 0, 3));                 // xy yz zx
    const F4 by_w = times(__builtin_shufflevector(twice, twice, 2, 0, 1, 3), w);              // zw xw yw
    const F4 plus = mixed + by_w, less = mixed - by_w;
    const F4 line = splat(1) - (__builtin_shufflevector(squares, squares, 1, 0, 0, 3) + __builtin_shufflevector(squares, squares, 2, 2, 1, 3));
    const F4 right = __builtin_shufflevector(__builtin_shufflevector(line, plus, 0, 4, 0, 4), less, 0, 1, 6, 6);
    const F4 up = __builtin_shufflevector(__builtin_shufflevector(less, line, 0, 5, 0, 5), plus, 0, 1, 5, 5);
    const F4 at = __builtin_shufflevector(__builtin_shufflevector(plus, less, 2, 5, 2, 5), line, 0, 1, 6, 6);
    const U4 three = {0, 0, 0, 3};
    const auto put = [&](int k, U4 v, U4 last) { store(o + k * 16, (F4)((v & kXyz) | (last & ~kXyz))); };
    put(0, (U4)right, three);
    put(1, (U4)up, load(o + 16));
    put(2, (U4)at, load(o + 32));
    put(3, __builtin_shufflevector(place, place, 1, 2, 3, 3), load(o + 48));
    return true;
}

bool matrix_copy(p3fes::EEContext& ctx, std::uint32_t to, std::uint32_t from) {
    if ((to | from) & 15u) return false;
    std::uint8_t *const t = ctx.memory->fast_ptr(to, 16), *const f = ctx.memory->fast_ptr(from, 16);
    if (!t || !f || ctx.memory->fast_ptr(to + 48, 16) != t + 48 || ctx.memory->fast_ptr(from + 48, 16) != f + 48 || (t < f + 64 && f < t + 64)) return false;
    copy(t, f, 64);
    return true;
}

} // namespace p3fes360

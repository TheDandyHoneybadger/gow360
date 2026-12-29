#include "meshes.h"

#include "bytes.h"
#include "p3fes/vu1/vu1_aot.h"
#include "vec.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace p3fes360 {

using namespace vec;
using p3fes::vu1::VU1State;

// Four vertices of a batch as they came, a value of all four to a vector.
struct Four {
    F4 x, y, z, nx, ny, nz, r, g, b, a, u, v;
};

// Quadwords of VU1's memory every batch of an object shares.
constexpr u32 kBones = 0x2B8, kLightRows = 0x3D0, kLights = 0x3D4, kRows = 0x3F0, kFog = 0x3F6, kScale = 0x3F7, kMiddle = 0x3F8, kShift = 0x3F9, kTag = 0x3FA,
              kMaterial = 0x3FB, kStrength = 0x3FC, kGuard = 0x3FD, kFlags = 0x3FF, kQuads = 1024;
enum : u32 { kFlagFog = 1, kFlagCull = 2, kFlagList = 4, kFlagClip = 8 };

// A batch read out of VU1's memory: all the rest of the work takes, wherever it is done.
struct MeshJob {
    alignas(16) u8 shared[(kQuads - kLightRows) * 16];  // from the light's rows on
    F4 rows[4], off;
    MeshProgram program = MeshProgram::None;
    u32 n = 0;
    std::vector<Four> fours;
};

// What the rest of the work leaves between its steps.
struct MeshWork {
    static constexpr u32 kGroups = Mesh::kMost / 4;
    F4 cx[kGroups], cy[kGroups], cw[kGroups];  // before the division
    U4 out[kGroups];                           // past which planes of the guard band, a bit for each
    U4 culled[kGroups];                        // the triangle this vertex ends
    F4 fog[kGroups];
};

namespace {

constexpr bool kBig = __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__;

// ---- vectors ----
P3_VEC U4 splat(u32 x) { return U4{x, x, x, x}; }
P3_VEC F4 madd(F4 a, F4 b, F4 c) {  // a * b + c
#if defined(__ALTIVEC__)
    return (F4)vec_madd((__vector float)a, (__vector float)b, (__vector float)c);
#else
    return a * b + c;
#endif
}
P3_VEC F4 nmsub(F4 a, F4 b, F4 c) {  // c - a * b
#if defined(__ALTIVEC__)
    return (F4)vec_nmsub((__vector float)a, (__vector float)b, (__vector float)c);
#else
    return c - a * b;
#endif
}
P3_VEC F4 over(F4 a, F4 b) {  // a / b, as compat/vu1/vu1_aot_rt.h divides
#if defined(__ALTIVEC__)
    const F4 one = vec::splat(1.0f);
    F4 inv = (F4)vec_re((__vector float)b);
    inv = madd(nmsub(b, inv, one), inv, inv);
    inv = madd(nmsub(b, inv, one), inv, inv);
    const F4 guess = a * inv;
    return madd(nmsub(b, guess, a), inv, guess);
#else
    return a / b;
#endif
}
P3_VEC F4 one_over_root(F4 x) {
#if defined(__ALTIVEC__)
    const F4 one = vec::splat(1.0f), half = vec::splat(0.5f);
    F4 y = (F4)vec_rsqrte((__vector float)x);
    for (int k = 0; k < 2; ++k) y = madd(nmsub(x, y * y, one), y * half, y);
    return y;
#else
    F4 r;
    for (int i = 0; i < 4; ++i) r[i] = 1.0f / std::sqrt(x[i]);
    return r;
#endif
}
template <int Fraction>
P3_VEC I4 fixed(F4 x) {  // toward zero; what does not fit is the last value that does, what is no number zero
#if defined(__ALTIVEC__)
    return (I4)vec_cts((__vector float)x, Fraction);
#else
    I4 r;
    for (int i = 0; i < 4; ++i) {
        const float f = x[i] * static_cast<float>(1u << Fraction);
        r[i] = f != f ? 0 : f >= 2147483648.0f ? 0x7FFFFFFF : f < -2147483648.0f ? -0x7FFFFFFF - 1 : static_cast<s32>(f);
    }
    return r;
#endif
}
template <int Fraction>
P3_VEC F4 value(I4 x) {
#if defined(__ALTIVEC__)
    return (F4)vec_ctf((__vector signed int)x, Fraction);
#else
    return __builtin_convertvector(x, F4) * (1.0f / static_cast<float>(1u << Fraction));
#endif
}
P3_VEC U4 lq(const u8* p) {  // memory's little-endian words
    const U16 b = *reinterpret_cast<const U16*>(p);
    if constexpr (!kBig) return (U4)b;
    return (U4)__builtin_shufflevector(b, b, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}
P3_VEC F4 lf(const u8* p) { return (F4)lq(p); }
template <int L>
P3_VEC F4 all(F4 v) { return __builtin_shufflevector(v, v, L, L, L, L); }
P3_VEC void turn(F4& a, F4& b, F4& c, F4& d) {
    const F4 ab = __builtin_shufflevector(a, b, 0, 4, 1, 5), cd = __builtin_shufflevector(c, d, 0, 4, 1, 5);
    const F4 ef = __builtin_shufflevector(a, b, 2, 6, 3, 7), gh = __builtin_shufflevector(c, d, 2, 6, 3, 7);
    a = __builtin_shufflevector(ab, cd, 0, 1, 4, 5);
    b = __builtin_shufflevector(ab, cd, 2, 3, 6, 7);
    c = __builtin_shufflevector(ef, gh, 0, 1, 4, 5);
    d = __builtin_shufflevector(ef, gh, 2, 3, 6, 7);
}
P3_VEC F4 before1(F4 last, F4 now) { return __builtin_shufflevector(last, now, 3, 4, 5, 6); }  // of the vertex one earlier
P3_VEC F4 before2(F4 last, F4 now) { return __builtin_shufflevector(last, now, 2, 3, 4, 5); }

// ---- memory ----
const u8* at(const VU1State& s, u32 quad) { return s.data + quad * 16u; }
const u8* at(const MeshJob& j, u32 quad) { return j.shared + (quad - kLightRows) * 16u; }
template <class From>
u32 word(const From& s, u32 quad, u32 lane) {
    u32 v;
    std::memcpy(&v, at(s, quad) + lane * 4u, 4);
    return kBig ? __builtin_bswap32(v) : v;
}
template <class From>
float number(const From& s, u32 quad, u32 lane) {
    u32 v = word(s, quad, lane);
    if (!(v & 0x7F800000u)) v &= 0x80000000u;
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

constexpr MeshLayout kLayouts[] = {
    {},
    {0x6B8D4C, 0x33 * 8, 0x72D * 8, {0x228, 0x2FC}, {0x1B2, 0x22A, 0x1F3, 0x282, 0x2C6, 0x34B, 0x311, 0x3B3, 0x3FF, 0x59E}},
    {0x6F8B1C, 0x33 * 8, 0x787 * 8, {0x1AE, 0x235}, {0x20C, 0x284, 0x24D, 0x2DC, 0x320, 0x3A5, 0x36B, 0x40D, 0x459, 0x5F8}},
    {0x6F598C, 0x25 * 8, 0x627 * 8, {0x1AE, 0x235}, {0x1FE, 0x1FE, 0x246, 0x246, 0x27B, 0x27B, 0x2D3, 0x2D3, 0x319, 0x4AB}},
};

// ---- vertices ----
// The matrix of a vertex: up to four bones by their weights. A weight's low half is also the bone's place, so a weight of
// nothing has bits, and may point at anything: it takes rows of zeros.
alignas(16) constexpr u8 kNoBone[64] = {};
struct Bones {
    const VU1State& s;
    u32 wrong = 0;
    P3_VEC const u8* rows(const u8* weights, u32 j) {
        u32 w;
        std::memcpy(&w, weights + j * 4u, 4);
        if constexpr (kBig) w = __builtin_bswap32(w);
        const u32 q = (kBones + (w & 0xFFFFu)) & (kQuads - 1u);
        const bool counts = (w & 0x7F800000u) != 0;
        wrong |= counts && q > kQuads - 4u;
        return counts ? at(s, q) : kNoBone;
    }
};
P3_VEC void skin(Bones& bones, const u8* weights, F4& p, F4& n) {
    const F4 w = lf(weights);
    const u8 *b0 = bones.rows(weights, 0), *b1 = bones.rows(weights, 1), *b2 = bones.rows(weights, 2), *b3 = bones.rows(weights, 3);
    const F4 w0 = all<0>(w), w1 = all<1>(w);
    F4 m0 = madd(lf(b1), w1, lf(b0) * w0), m1 = madd(lf(b1 + 16), w1, lf(b0 + 16) * w0);
    F4 m2 = madd(lf(b1 + 32), w1, lf(b0 + 32) * w0), m3 = madd(lf(b1 + 48), w1, lf(b0 + 48) * w0);
    if (b2 != kNoBone || b3 != kNoBone) {
        const F4 w2 = all<2>(w), w3 = all<3>(w);
        m0 = madd(lf(b3), w3, madd(lf(b2), w2, m0));
        m1 = madd(lf(b3 + 16), w3, madd(lf(b2 + 16), w2, m1));
        m2 = madd(lf(b3 + 32), w3, madd(lf(b2 + 32), w2, m2));
        m3 = madd(lf(b3 + 48), w3, madd(lf(b2 + 48), w2, m3));
    }
    p = madd(m2, all<2>(p), madd(m1, all<1>(p), madd(m0, all<0>(p), m3)));
    n = madd(m2, all<2>(n), madd(m1, all<1>(n), m0 * all<0>(n)));
}

template <bool Skinned, bool Morphed>
bool fetch(const VU1State& s, u32 top, u32 n, float morph, Four* to) {
    constexpr u32 kStride = (Skinned ? 5u : 4u) * 16u;
    const u8* from = at(s, top);
    const u8 *to_p = from + n * kStride, *to_n = to_p + n * 16u;  // the shape morphed to
    const F4 keep = vec::splat(1.0f - morph), take = vec::splat(morph);
    Bones bones{s};
    for (u32 g = 0; g < (n + 3) / 4; ++g) {
        Four& l = to[g];
        F4 p[4], m[4];
        for (u32 i = 0; i < 4; ++i) {  // past the last vertex: whatever is there, for nobody
            const u8* q = from + std::min(g * 4 + i, n - 1) * kStride;
            p[i] = lf(q);
            m[i] = value<7>((I4)lq(q + 48));
            if constexpr (Morphed) {
                const u32 k = std::min(g * 4 + i, n - 1) * 16u;
                p[i] = madd(lf(to_p + k), take, p[i] * keep);
                m[i] = madd(value<7>((I4)lq(to_n + k)), take, m[i] * keep);
            }
            if constexpr (Skinned) skin(bones, q + 64, p[i], m[i]);
        }
        turn(p[0], p[1], p[2], p[3]);
        l.x = p[0], l.y = p[1], l.z = p[2];
        turn(m[0], m[1], m[2], m[3]);
        l.nx = m[0], l.ny = m[1], l.nz = m[2];
        const u8* q[4];
        for (u32 i = 0; i < 4; ++i) q[i] = from + std::min(g * 4 + i, n - 1) * kStride;
        F4 u0 = lf(q[0] + 16), u1 = lf(q[1] + 16), u2 = lf(q[2] + 16), u3 = lf(q[3] + 16);
        const F4 a = __builtin_shufflevector(u0, u1, 0, 4, 1, 5), b = __builtin_shufflevector(u2, u3, 0, 4, 1, 5);
        l.u = __builtin_shufflevector(a, b, 0, 1, 4, 5);
        l.v = __builtin_shufflevector(a, b, 2, 3, 6, 7);
        F4 c0 = lf(q[0] + 32), c1 = lf(q[1] + 32), c2 = lf(q[2] + 32), c3 = lf(q[3] + 32);
        turn(c0, c1, c2, c3);  // integers
        l.r = value<0>((I4)c0), l.g = value<0>((I4)c1), l.b = value<0>((I4)c2), l.a = value<0>((I4)c3);
    }
    return !bones.wrong;
}

// ---- light ----
struct Three {
    float x, y, z;
};
Three through(const MeshJob& s, u32 quad) {  // a direction by the light's matrix
    const float x = number(s, quad, 0), y = number(s, quad, 1), z = number(s, quad, 2);
    const auto row = [&](u32 i) { return number(s, kLightRows, i) * x + number(s, kLightRows + 1, i) * y + number(s, kLightRows + 2, i) * z; };
    return {row(0), row(1), row(2)};
}

// Whether the list of lights ends.
bool lights_end(const VU1State& s) {
    for (u32 at_light = kLights; at_light <= kRows - 3;) {
        const u32 kind = word(s, at_light, 3) & 0xFFFFu;
        if (kind == 2) at_light += 1;
        else if (kind == 1 || kind == 0x80) at_light += 2;
        else if (kind == 0x81 || kind == 0x82) at_light += 3;
        else return true;
    }
    return false;
}

void light(const MeshJob& s, u32 groups, Four* fours) {
    const F4 none = {};
    u32 at_light = kLights;
    for (;;) {
        const u32 kind = word(s, at_light, 3) & 0xFFFFu;
        const float strength = number(s, kStrength, kind == 2 ? 0 : 2);
        const F4 r = vec::splat(number(s, at_light, 0) * strength), g = vec::splat(number(s, at_light, 1) * strength), b = vec::splat(number(s, at_light, 2) * strength);
        if (kind == 2) {  // from everywhere
            for (u32 i = 0; i < groups; ++i) fours[i].r += r, fours[i].g += g, fours[i].b += b;
            at_light += 1;
        } else if (kind == 1) {  // from far away
            const Three d = through(s, at_light + 1);
            const float back = -number(s, kLightRows + 3, 3);
            const F4 x = vec::splat(d.x * back), y = vec::splat(d.y * back), z = vec::splat(d.z * back);
            for (u32 i = 0; i < groups; ++i) {
                Four& l = fours[i];
                const F4 much = most_of(madd(l.nz, z, madd(l.ny, y, l.nx * x)), none);
                l.r = madd(r, much, l.r), l.g = madd(g, much, l.g), l.b = madd(b, much, l.b);
            }
            at_light += 2;
        } else if (kind >= 0x80 && kind <= 0x82) {  // from a point; from there in a cone; in one with a soft edge
            const Three p = through(s, at_light + 1);
            const float unit = number(s, kLightRows + 3, 3);
            const F4 x = vec::splat(p.x + number(s, kLightRows + 3, 0)), y = vec::splat(p.y + number(s, kLightRows + 3, 1)), z = vec::splat(p.z + number(s, kLightRows + 3, 2));
            const F4 reach = vec::splat(1.0f / (number(s, at_light + 1, 3) * number(s, kLightRows, 3)));
            F4 cx = none, cy = none, cz = none, edge = none, scale = none, start = none;
            if (kind != 0x80) {
                const Three d = through(s, at_light + 2);
                const float width = number(s, at_light + 2, 3);
                cx = vec::splat(d.x * unit), cy = vec::splat(d.y * unit), cz = vec::splat(d.z * unit);
                const float per = 1.0f / (unit + width * unit);
                edge = vec::splat(width * unit), scale = vec::splat(per), start = vec::splat(width * unit * per);
            }
            for (u32 i = 0; i < groups; ++i) {
                Four& l = fours[i];
                const F4 dx = x - l.x, dy = y - l.y, dz = z - l.z;
                const F4 near = one_over_root(most_of(madd(dy, dy, madd(dz, dz, dx * dx)), vec::splat(1e-30f)));
                const F4 facing = most_of(madd(dy, l.ny, madd(dz, l.nz, dx * l.nx)), none);
                F4 much = facing * (near - reach);
                F4 cr = most_of(r * much, none), cg = most_of(g * much, none), cb = most_of(b * much, none);
                if (kind != 0x80) {
                    const F4 along = madd(dy, cy, madd(dz, cz, dx * cx)) * near;
                    const F4 share = kind == 0x81 ? (F4)((U4)vec::splat(1.0f) & (U4)(along <= edge)) : most_of(nmsub(scale, along, start), none);
                    cr *= share, cg *= share, cb *= share;
                }
                l.r += cr, l.g += cg, l.b += cb;
            }
            at_light += kind == 0x80 ? 2 : 3;
        } else {
            return;
        }
    }
}

// ---- triangles past the guard band ----
struct Corner {
    float x, y, w, u, v, c[4];
};
struct Clipper {
    float sx, sy, z0, zw;               // to the planes: |x * sx|, |y * sy| and |z0 + w * zw| up to w
    float ox, oy, oz, depth, fs, fnear;  // to the screen
    bool fogged;

    float inside(const Corner& p, u32 plane) const {
        const float v = plane < 2 ? p.x * sx : plane < 4 ? p.y * sy : z0 + p.w * zw;
        return plane & 1 ? p.w + v : p.w - v;
    }
    u16 put(const Corner& p, Mesh& out) const {
        MeshVertex o;
        const float q = 1.0f / p.w;
        const I4 place = fixed<4>(F4{ox + p.x * q, oy + p.y * q, oz + depth * q, std::min(std::max(p.w * fs - fnear, 0.0f), 255.0f)});
        o.place[0] = place[0] & 0xFFFF, o.place[1] = place[1] & 0xFFFF;
        o.place[2] = fogged ? place[2] >> 4 & 0xFFFFFF : place[2];
        o.place[3] = place[3] >> 4 & 255;
        o.color = 0;
        for (int i = 0; i < 4; ++i) o.color |= (static_cast<u32>(static_cast<s32>(p.c[i])) & 255u) << (8 * i);
        o.s = p.u * q, o.t = p.v * q, o.q = q;
        if (out.vertices == out.v.size()) out.v.resize(out.v.size() * 2);
        out.v[out.vertices] = o;
        return static_cast<u16>(out.vertices++);
    }
};

float lane(const F4* v, u32 i) { return v[i / 4][i % 4]; }

// The triangles of a strip some of whose vertices are past a plane, each cut by all six.
void clip(const Clipper& c, const Four* fours, const MeshWork& l, u32 n, bool drawn_if_positive, Mesh& out) {
    const auto corner = [&](u32 i) {
        const Four& f = fours[i / 4];
        const u32 k = i % 4;
        return Corner{lane(l.cx, i), lane(l.cy, i), lane(l.cw, i), f.u[k], f.v[k], {f.r[k], f.g[k], f.b[k], f.a[k]}};
    };
    for (u32 k = 2; k < n; ++k) {
        const u32 past[3] = {l.out[(k - 2) / 4][(k - 2) % 4], l.out[(k - 1) / 4][(k - 1) % 4], l.out[k / 4][k % 4]};
        if (past[0] & past[1] & past[2]) continue;
        if (!(past[0] | past[1] | past[2])) {
            if (!l.culled[k / 4][k % 4]) out.corners.insert(out.corners.end(), {static_cast<u16>(k - 2), static_cast<u16>(k - 1), static_cast<u16>(k)});
            continue;
        }
        Corner shape[2][10];
        shape[0][0] = corner(k - 2), shape[0][1] = corner(k - 1), shape[0][2] = corner(k);
        u32 now = 0, count = 3;
        for (u32 plane = 0; plane < 6 && count >= 3; ++plane) {
            u32 made = 0;
            for (u32 i = 0; i < count; ++i) {
                const Corner &p = shape[now][i], &q = shape[now][i + 1 < count ? i + 1 : 0];
                const float a = c.inside(p, plane), b = c.inside(q, plane);
                if (a >= 0) shape[now ^ 1][made++] = p;
                if ((a >= 0) == (b >= 0)) continue;
                const float t = a / (a - b);
                Corner& m = shape[now ^ 1][made++];
                m.x = p.x + (q.x - p.x) * t, m.y = p.y + (q.y - p.y) * t, m.w = p.w + (q.w - p.w) * t;
                m.u = p.u + (q.u - p.u) * t, m.v = p.v + (q.v - p.v) * t;
                for (int j = 0; j < 4; ++j) m.c[j] = p.c[j] + (q.c[j] - p.c[j]) * t;
            }
            now ^= 1;
            count = made;
        }
        if (count < 3) continue;
        const Corner* s = shape[now];
        // Which way round it is on the screen.
        float area = 0;
        const float x0 = s[0].x / s[0].w, y0 = s[0].y / s[0].w;
        for (u32 i = 1; i + 1 < count; ++i)
            area += (s[i].x / s[i].w - x0) * (s[i + 1].y / s[i + 1].w - y0) - (s[i + 1].x / s[i + 1].w - x0) * (s[i].y / s[i].w - y0);
        if (((area >= 0) != ((k & 1) != 0)) != drawn_if_positive) continue;
        const u16 first = c.put(s[0], out);
        for (u32 i = 1; i < count; ++i) c.put(s[i], out);
        for (u32 i = 1; i + 1 < count; ++i)
            out.corners.insert(out.corners.end(), {first, static_cast<u16>(first + i), static_cast<u16>(first + i + 1)});
    }
}

} // namespace

const MeshLayout& mesh_layout(MeshProgram p) { return kLayouts[static_cast<u32>(p)]; }

void mesh_begin(MeshProgram p, VU1State& s) {
    const auto set = [&](u32 r, u32 i, float f) { std::memcpy(&s.vf[r][i], &f, 4); };
    const float sx = number(s, kScale, 0), sy = number(s, kScale, 1), sz = number(s, kScale, 2);
    for (u32 r = 0; r < 4; ++r) {
        const float x = number(s, kRows + r, 0), y = number(s, kRows + r, 1), z = number(s, kRows + r, 2), w = number(s, kRows + r, 3);
        // The middle of the picture is half of w off; without a division w counts as 1.
        const float half = p == MeshProgram::SkinnedFlat ? (r == 3 ? 0.5f : 0.0f) : w * 0.5f;
        set(28 + r, 0, (x - half) * sx);
        set(28 + r, 1, (y - half) * sy);
        set(28 + r, 2, p == MeshProgram::SkinnedFlat ? z * sz : r == 3 ? sz : 0.0f);
        set(28 + r, 3, w);
    }
    set(2, 0, number(s, kMiddle, 0) + number(s, kShift, 0));
    set(2, 1, number(s, kMiddle, 1) + number(s, kShift, 1));
    set(2, 2, number(s, kMiddle, 2));
    set(2, 3, 0.0f);
    const MeshLayout& m = mesh_layout(p);
    const u32 flags = word(s, kFlags, 0);
    const u32 kind = !(flags & kFlagCull) ? (flags & kFlagList ? 2 : 0) + (flags & kFlagFog) : flags & kFlagClip ? (flags & kFlagList ? 9 : 8) : (flags & kFlagList ? 6 : 4) + (flags & kFlagFog);
    s.vi[12] = m.goes_on[kind];
    const u32 stored = kBig ? __builtin_bswap32(m.goes_on[kind]) : m.goes_on[kind];
    std::memcpy(s.data + kFlags * 16u + 4, &stored, 4);
    s.vi[13] = static_cast<u16>(m.buffer[0]);
    s.vi[14] = static_cast<u16>(m.buffer[1]);
}

void mesh_end(MeshProgram p, VU1State& s) {
    const MeshLayout& m = mesh_layout(p);
    s.tpc = s.pc = m.end;
    s.running = s.ending = false;
    s.vi[15] = static_cast<u16>(m.start / 8u);
    std::swap(s.vi[13], s.vi[14]);
}

bool mesh_fetch(MeshProgram p, const VU1State& s, MeshJob& job) {
    const u32 n = s.itop & 1023u, top = s.top & 1023u, flags = word(s, kFlags, 0);
    const bool skinned = p != MeshProgram::Plain, list = flags & kFlagList, clips = (flags & kFlagCull) && (flags & kFlagClip);
    const bool fogs = p == MeshProgram::SkinnedFlat || clips || (flags & kFlagFog);
    // The packet's tag: PRIM with it, and s t q, colour, place for each vertex.
    const u32 tag = word(s, kTag, 1), order = word(s, kTag, 2) & 0xFFFu, prim = tag >> 15 & 0x7FFu;
    if (n < 3 || n > Mesh::kMost || !(tag >> 14 & 1u) || (tag >> 26 & 3u) || tag >> 28 != 3 || (order != 0x412u && order != 0x512u)) return false;
    if ((prim & 7u) != (list ? 3u : 4u) || (prim >> 8 & 1u) || (clips && list)) return false;
    if ((prim >> 5 & 1u) && !(fogs && order == 0x412u)) return false;
    const float morph = number(s, kStrength, 3);
    if (top + n * (skinned ? 5u : 4u) + (morph != 0 ? n * 2u : 0u) > kQuads) return false;
    if ((word(s, kLights, 3) & 0xFFFFu) != 0 && !lights_end(s)) return false;
    if (job.fours.size() < (n + 3) / 4) job.fours.resize((n + 3) / 4);
    Four* const to = job.fours.data();
    if (skinned ? !(morph != 0 ? fetch<true, true>(s, top, n, morph, to) : fetch<true, false>(s, top, n, morph, to))
                : !(morph != 0 ? fetch<false, true>(s, top, n, morph, to) : fetch<false, false>(s, top, n, morph, to)))
        return false;
    job.program = p;
    job.n = n;
    vec::copy(job.shared, at(s, kLightRows), sizeof job.shared);
    vec::copy(job.rows, s.vf[28], sizeof job.rows);
    vec::copy(&job.off, s.vf[2], sizeof job.off);
    return true;
}

bool mesh_finish(MeshJob& s, MeshWork& l, Mesh& out) {
    out.vertices = 0;
    out.corners.clear();
    const u32 n = s.n, flags = word(s, kFlags, 0), tag = word(s, kTag, 1);
    const bool flat = s.program == MeshProgram::SkinnedFlat, list = flags & kFlagList, guarded = flags & kFlagCull, clips = guarded && (flags & kFlagClip);
    const bool fogs = flat || clips || (flags & kFlagFog);
    out.prim = tag >> 15 & 0x7FFu;
    out.fogged = (word(s, kTag, 2) & 0xFFFu) == 0x412u;
    const u32 groups = (n + 3) / 4;
    Four* const fours = s.fours.data();
    const bool lit = (word(s, kLights, 3) & 0xFFFFu) != 0;
    if (lit) light(s, groups, fours);
    const F4 mr = vec::splat(number(s, kMaterial, 0)), mg = vec::splat(number(s, kMaterial, 1)), mb = vec::splat(number(s, kMaterial, 2)), ma = vec::splat(number(s, kMaterial, 3));
    const F4 full = vec::splat(lit ? 255.0f : 3.4e38f);

    const F4 *const row = s.rows, off = s.off;
    const F4 xx = all<0>(row[0]), xy = all<0>(row[1]), xz = all<0>(row[2]), x1 = all<0>(row[3]);
    const F4 yx = all<1>(row[0]), yy = all<1>(row[1]), yz = all<1>(row[2]), y1 = all<1>(row[3]);
    const F4 zx = all<2>(row[0]), zy = all<2>(row[1]), zz = all<2>(row[2]), z1 = all<2>(row[3]);
    const F4 wx = all<3>(row[0]), wy = all<3>(row[1]), wz = all<3>(row[2]), w1 = all<3>(row[3]);
    const F4 ox = all<0>(off), oy = all<1>(off), oz = all<2>(off), one = vec::splat(1.0f), none = {};
    const float fs = number(s, kFog, 2), near = number(s, kFog, 3) * fs;
    const F4 fog_scale = vec::splat(fs), fog_near = vec::splat(near), fog_most = vec::splat(255.0f);
    const float guard[4] = {number(s, kGuard, 1), number(s, kGuard + 1, 1), number(s, kGuard, 2), number(s, kGuard + 1, 2)};
    const F4 gx = vec::splat(guard[0]), gy = vec::splat(guard[1]), gz = vec::splat(guard[2]), gw = vec::splat(guard[3]);
    const U4 one_bit[6] = {splat(1u), splat(2u), splat(4u), splat(8u), splat(16u), splat(32u)};

    // Whether a triangle goes undrawn: by the way it faces and, in the guarded kinds, a corner past the guard band.
    const u32 mode = word(s, kFlags, 2) & 0xFFFFu;
    const auto undrawn = [&](u32 faces, u32 past) {
        if (flat || (fogs && !clips)) return (faces * 0x20u + (guarded && !clips ? past : 0u)) != mode;
        return (((((mode + 0x7FE0u) | 0x7FE0u) + faces * 0x20u) & 0x8000u) != 0) || (guarded && !clips && past);
    };
    const U4 drop[4] = {splat(undrawn(0, 0) ? ~0u : 0u), splat(undrawn(1, 0) ? ~0u : 0u), splat(undrawn(0, 1) ? ~0u : 0u), splat(undrawn(1, 1) ? ~0u : 0u)};
    const U4 other = list ? U4{} : U4{0, ~0u, 0, ~0u};  // every other triangle of a strip is the other way round

    out.vertices = n;
    F4 last_x = {}, last_y = {};
    U4 last_out = {};
    U4 all_out = splat(~0u), any_out = {};
    for (u32 i = 0; i < groups; ++i) {
        Four& f = fours[i];
        const F4 x = f.x, y = f.y, z = f.z;
        f.r = least_of(f.r, full) * mr, f.g = least_of(f.g, full) * mg, f.b = least_of(f.b, full) * mb, f.a = least_of(f.a, full) * ma;
        const F4 cx = madd(xz, z, madd(xy, y, madd(xx, x, x1))), cy = madd(yz, z, madd(yy, y, madd(yx, x, y1))), cw = madd(wz, z, madd(wy, y, madd(wx, x, w1)));
        F4 q = one, sx = cx, sy = cy, sz;
        if (flat) {
            sz = madd(zz, z, madd(zy, y, madd(zx, x, z1)));
        } else {
            if (fogs && !clips) {
                const F4 far = madd(wz * fog_scale, z, madd(wy * fog_scale, y, madd(wx * fog_scale, x, w1 * fog_scale)));
                q = over(fog_scale, far);
            } else {
                q = over(one, cw);
            }
            q = (F4)((U4)q & (U4)(q == q));
            sx = cx * q, sy = cy * q;
            sz = madd(zz, z, z1) * q;
        }
        const F4 fog = least_of(most_of(nmsub(cw, -fog_scale, -fog_near), none), fog_most);
        U4 past = {};
        if (guarded) {
            const F4 to = flat ? one : (F4)((U4)cw & splat(0x7FFFFFFFu)), tx = cx * gx, ty = cy * gy, tz = madd(cw, gw, gz);
            past = ((U4)(tx > to) & one_bit[0]) | ((U4)(tx < -to) & one_bit[1]) | ((U4)(ty > to) & one_bit[2]) | ((U4)(ty < -to) & one_bit[3]) |
                   ((U4)(tz > to) & one_bit[4]) | ((U4)(tz < -to) & one_bit[5]);
            const U4 real = i + 1 < groups || n % 4 == 0 ? splat(~0u) : (U4)(I4{0, 1, 2, 3} < (I4)splat(n % 4));
            all_out &= past | ~real, any_out |= past & real;
        }
        // Twice the triangle's area, by its sign the way it faces.
        const F4 bx = before1(last_x, sx), by = before1(last_y, sy), ax = before2(last_x, sx), ay = before2(last_y, sy);
        const F4 area = nmsub(bx - sx, by - ay, (bx - ax) * (by - sy));
        const U4 faces = (U4)((I4)area >> 31) ^ other;
        const U4 beside = (past | (U4)before1((F4)last_out, (F4)past) | (U4)before2((F4)last_out, (F4)past)) != 0u;
        l.culled[i] = (beside & ((faces & drop[3]) | (~faces & drop[2]))) | (~beside & ((faces & drop[1]) | (~faces & drop[0])));
        last_x = sx, last_y = sy, last_out = past;
        l.cx[i] = cx, l.cy[i] = cy, l.cw[i] = cw, l.out[i] = past, l.fog[i] = fog;

        F4 px = (F4)((U4)fixed<4>(sx + ox) & splat(0xFFFFu)), py = (F4)((U4)fixed<4>(sy + oy) & splat(0xFFFFu));
        const I4 depth = fixed<4>(sz + oz);
        F4 pz = out.fogged ? (F4)((U4)(depth >> 4) & splat(0xFFFFFFu)) : (F4)depth;
        F4 pf = (F4)(fixed<0>(fog) & (I4)splat(255u));
        turn(px, py, pz, pf);
        const U4 c = ((U4)fixed<0>(f.r) & splat(255u)) | ((U4)fixed<0>(f.g) & splat(255u)) << 8 | ((U4)fixed<0>(f.b) & splat(255u)) << 16 | (U4)fixed<0>(f.a) << 24;
        F4 c0 = (F4)c, c1 = f.u * q, c2 = f.v * q, c3 = q;
        turn(c0, c1, c2, c3);
        F4* to = reinterpret_cast<F4*>(&out.v[i * 4]);
        to[0] = px, to[1] = c0, to[2] = py, to[3] = c1, to[4] = pz, to[5] = c2, to[6] = pf, to[7] = c3;
    }
    if (clips) {
        if (all_out[0] & all_out[1] & all_out[2] & all_out[3]) return true;  // all past one plane: nothing to draw
        if (any(any_out)) {
            if (flat) return false;
            clip(Clipper{guard[0], guard[1], guard[2], guard[3], off[0], off[1], off[2], row[3][2], fs, near, out.fogged}, fours, l, n, !undrawn(1, 0), out);
            return true;
        }
    }
    out.corners.resize(n * 3);
    u16* to = out.corners.data();
    const u32* culled = reinterpret_cast<const u32*>(l.culled);
    for (u32 i = 2; i < n; i += list ? 3 : 1) {
        to[0] = static_cast<u16>(i - 2), to[1] = static_cast<u16>(i - 1), to[2] = static_cast<u16>(i);
        to += culled[i] ? 0 : 3;
    }
    out.corners.resize(static_cast<std::size_t>(to - out.corners.data()));
    return true;
}

bool mesh_may_refuse(const MeshJob& s) {
    const u32 flags = word(s, kFlags, 0);
    return s.program == MeshProgram::SkinnedFlat && (flags & kFlagCull) && (flags & kFlagClip);
}

bool mesh_batch(MeshProgram p, const VU1State& s, MeshWork& work, Mesh& out) {
    MeshJob job;
    return mesh_fetch(p, s, job) && mesh_finish(job, work, out);
}

// ---- in VU1's place ----

MeshProgram Meshes::resident(const p3fes::vu1::MicroMemory& m) {
    if (m.generation() == generation_) return program_;
    generation_ = m.generation();
    program_ = MeshProgram::None;
    const auto* programs = p3fes::vu1::aot_programs();
    for (u32 i = 0; i < p3fes::vu1::aot_program_count(); ++i)
        for (const MeshProgram p : {MeshProgram::Plain, MeshProgram::Skinned, MeshProgram::SkinnedFlat})
            if (programs[i].code_va == mesh_layout(p).code && same_bytes(m.bytes().data(), programs[i].image, programs[i].pairs * 8u)) return program_ = p;
    return program_;
}

std::unique_ptr<MeshJob> Meshes::take() {
    std::unique_lock lock(m_);
    // The GS's thread behind by this many is given time: they take up memory.
    room_.wait(lock, [this] { return out_ < kMostOut; });
    ++out_;
    if (free_.empty()) return std::make_unique<MeshJob>();
    std::unique_ptr<MeshJob> job = std::move(free_.back());
    free_.pop_back();
    return job;
}

void Meshes::give(MeshJob* job) {
    {
        const std::lock_guard lock(m_);
        free_.emplace_back(job);
        if (out_-- != kMostOut) return;
    }
    room_.notify_one();
}

std::unique_ptr<MeshWork, void (*)(MeshWork*)> mesh_work() {
    return {new MeshWork, [](MeshWork* w) { delete w; }};
}

static void no_denormals() {  // each thread's own to say
#if defined(__ALTIVEC__)
    vec_mtvscr((__vector unsigned int){0, 0, 0, 0x10000});
#endif
}

Meshes::Meshes(Draw draw, Emit emit) : draw_(std::move(draw)), emit_(std::move(emit)) {}
Meshes::~Meshes() = default;

bool Meshes::run(const p3fes::gs::VuRunInfo& r, p3fes::vu1::VU1Interpreter& vu) {
    VU1State& s = vu.state();
    const MeshProgram p = resident(s.micro);
    if (p == MeshProgram::None) return false;
    const bool starts = r.op != 0x17;
    if (r.gif_busy || (starts ? r.imm != 0 : s.tpc != mesh_layout(p).end)) {
        ++left_;
        return false;
    }
    no_denormals();
    if (starts) mesh_begin(p, s);  // the program does the same again should it have to run
    std::unique_ptr<MeshJob> job = take();
    bool can = mesh_fetch(p, s, *job);
    if (can && mesh_may_refuse(*job)) {
        MeshJob twin = *job;
        can = mesh_finish(twin, *mesh_work(), *std::make_unique<Mesh>());
    }
    if (!can) {
        give(job.release());
        ++left_;
        return false;
    }
    mesh_end(p, s);
    ++drawn_;
    // The rest on the GS's thread, which has less to do than this one.
    emit_([this, job = job.release()] {
        no_denormals();
        mesh_finish(*job, *work_, mesh_);
        give(job);
        if (mesh_.corners.empty()) return;
        triangles_ += static_cast<u32>(mesh_.corners.size() / 3);
        draw_(mesh_);
    });
    return true;
}

std::string Meshes::report() {
    const std::string out = std::to_string(drawn_) + " batches, " + std::to_string(triangles_) + " triangles; " + std::to_string(left_) + " left to VU1";
    drawn_ = triangles_ = left_ = 0;
    return out;
}

} // namespace p3fes360

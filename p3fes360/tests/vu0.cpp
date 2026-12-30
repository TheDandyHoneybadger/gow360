// compat/vu0.cpp against the decomp's own arithmetic, bit for bit.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "p3fes/ee/vu0.h"
#include "p3fes/ee_memory.h"
#include "p3fes360/skin.h"
#include "p3fes_recomp_rt.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

using namespace p3fes;
namespace vu0 = p3fes::ee::vu0;

namespace {
u32 word(std::mt19937& g, bool plain) {
    const u32 r = static_cast<u32>(g());
    const u32 usual = (r & 0x80FFFFFFu) | ((0x30u + g() % 28) << 23);
    if (plain) return g() % 8 ? usual : g() % 2 ? r & 0x80000000u : (r & 0x80000003u) | 0x3F800000u;
    switch (g() % 8) {
    case 0: return r & 0x80000000u;
    case 1: return r & 0x807FFFFFu;
    case 2: return r | 0x7F800000u;
    case 3: return (r & 0x80FFFFFFu) | 0x7E000000u;
    case 4: return (r & 0x87FFFFFFu);
    case 5: return r;
    default: return usual;
    }
}
}

TEST_CASE("every operation leaves the decomp's bits") {
    std::mt19937 g(11);
    auto a = std::make_unique<EEContext>(), b = std::make_unique<EEContext>();
    u64 bad[32] = {};
    for (int k = 0; k < 120000; ++k) {
        const bool plain = k & 3;
        for (auto& r : a->vu0.vf)
            for (u32& x : r) x = word(g, plain);
        const u32 vf0[4] = {0, 0, 0, 0x3F800000u};
        std::memcpy(a->vu0.vf[0], vf0, 16);
        for (u32& x : a->vu0.acc) x = word(g, plain);
        if (k % 5 == 0)  // sums that nearly or wholly cancel
            for (int i = 0; i < 4; ++i) a->vu0.vf[2][i] = a->vu0.vf[1][i] ^ 0x80000000u ^ (g() % 4), a->vu0.acc[i] = ee::fpu::mul(a->vu0.vf[1][i], a->vu0.vf[3][i]) ^ (g() % 3);
        a->vu0.i = word(g, plain), a->vu0.q = word(g, plain);
        const unsigned dest = k & 1 ? 15 : g() % 16, d = g() % 5, s = g() % 5, t = g() % 5, bc = g() % 4;
        unsigned n = 0;
        const auto check = [&](auto&& mine, auto&& theirs) {
            *b = *a;
            auto c = std::make_unique<EEContext>(*a);
            mine(*b);
            theirs(c->vu0);
            bad[n++] += std::memcmp(b->vu0.vf, c->vu0.vf, sizeof c->vu0.vf) != 0 || std::memcmp(b->vu0.acc, c->vu0.acc, 16) != 0;
        };
#define THREE(op) \
    check([&](EEContext& c) { rt::v##op(c, dest, d, s, t); }, [&](VU0State& v) { vu0::op(v, dest, d, s, t); }); \
    check([&](EEContext& c) { rt::v##op##_bc(c, dest, d, s, t, bc); }, [&](VU0State& v) { vu0::op##_bc(v, dest, d, s, t, bc); });
#define ACC(op) \
    check([&](EEContext& c) { rt::v##op(c, dest, s, t); }, [&](VU0State& v) { vu0::op(v, dest, s, t); }); \
    check([&](EEContext& c) { rt::v##op##_bc(c, dest, s, t, bc); }, [&](VU0State& v) { vu0::op##_bc(v, dest, s, t, bc); });
        THREE(add) THREE(sub) THREE(mul) THREE(madd) THREE(msub) ACC(adda) ACC(mula) ACC(madda) ACC(msuba)
        check([&](EEContext& c) { rt::vaddi(c, dest, d, s); }, [&](VU0State& v) { vu0::add_i(v, dest, d, s); });
        check([&](EEContext& c) { rt::vmuli(c, dest, d, s); }, [&](VU0State& v) { vu0::mul_i(v, dest, d, s); });
        check([&](EEContext& c) { rt::vmulq(c, dest, d, s); }, [&](VU0State& v) { vu0::mul_q(v, dest, d, s); });
        check([&](EEContext& c) { rt::vopmula(c, 14, s, t); }, [&](VU0State& v) { vu0::opmula(v, s, t); });
        check([&](EEContext& c) { rt::vopmsub(c, 14, d, s, t); }, [&](VU0State& v) { vu0::opmsub(v, d, s, t); });
    }
    for (u64 x : bad) CHECK(x == 0);
}

// compat/skin.cpp rounds to nearest: within a few units in the last place of the game's own instructions.
TEST_CASE("a bone's matrix is the game's but for the last bits") {
    std::mt19937 g(12);
    auto mem = std::make_unique<EEMemory>();
    auto c = std::make_unique<EEContext>();
    c->memory = mem.get();
    constexpr u32 kBone = 0x200000, kInverse = 0x201000, kOut = 0x202000;
    const auto value = [&] { return static_cast<float>(static_cast<int>(g() % 200001) - 100000) / 700.0f; };
    const auto put = [&](u32 at, u32 bits) {
        for (unsigned b = 0; b < 4; ++b) mem->main_ram()[at + b] = static_cast<u8>(bits >> (8 * b));
    };
    const auto get = [&](u32 at) {
        u32 v = 0;
        for (unsigned b = 0; b < 4; ++b) v |= u32{mem->main_ram()[at + b]} << (8 * b);
        return std::bit_cast<float>(v);
    };
    for (int k = 0; k < 4000; ++k) {
        const bool world = k & 1;
        float m[3][4][4];
        for (auto& a : m)
            for (auto& col : a)
                for (float& x : col) x = value();
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                put(kBone + i * 16 + j * 4, ee::fpu::bits(m[0][i][j])), put(kInverse + i * 16 + j * 4, ee::fpu::bits(m[1][i][j]));
                c->vu0.vf[13 + i][j] = ee::fpu::bits(m[2][i][j]);
            }
        if (k % 4 > 1)  // the flags of its matrices, and what a sine leaves of zero
            for (u32 at : {kBone, kInverse}) put(at + 12, 3), put(at + 4 * (g() % 3), k % 8 > 3 ? 0x24000001u : 0x00000007u), put(at + 28, 0xCDCDCDCDu * (at == kBone));
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) m[0][i][j] = j == 3 ? 0 : get(kBone + i * 16 + j * 4), m[1][i][j] = get(kInverse + i * 16 + j * 4);
        REQUIRE(p3fes360::skin_step(*c, kBone, kInverse, kOut, world));
        const auto product = [](const auto& a, const auto& b, double (&r)[4][4], double (&size)[4][4]) {
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) {
                    r[i][j] = size[i][j] = 0;
                    for (int n = 0; n < 4; ++n) {
                        const double p = double(a[n][j]) * (n == 3 ? (i == 3 ? 1.0 : 0.0) : double(b[i][n]));
                        r[i][j] += p, size[i][j] += std::fabs(p);
                    }
                }
        };
        double local[4][4], s1[4][4], all[4][4], s2[4][4], big[4][4], unused[4][4];
        product(m[1], m[0], local, s1);
        product(m[2], local, all, s2);
        float a2[4][4];
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) a2[i][j] = std::fabs(m[2][i][j]);
        product(a2, s1, big, unused);
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                REQUIRE(std::fabs(get(kOut + i * 16 + j * 4) - (world ? all : local)[i][j]) <= (world ? big : s1)[i][j] * 1e-6 + 1e-9);
    }
    // RwMatrixMultiply: every bit but the last few of the numbers, onto one of its own matrices too.
    for (int k = 0; k < 2000; ++k) {
        for (u32 at : {kBone, kInverse})
            for (int i = 0; i < 16; ++i) put(at + i * 4, i % 4 == 3 ? static_cast<u32>(g()) : ee::fpu::bits(value()));
        for (auto& r : c->vu0.vf)
            for (u32& x : r) x = static_cast<u32>(g());
        const u32 vf0[4] = {0, 0, 0, 0x3F800000u}, out = k % 3 == 0 ? kOut : k % 3 == 1 ? kBone : kInverse;
        std::memcpy(c->vu0.vf[0], vf0, 16);
        for (u32& x : c->vu0.acc) x = static_cast<u32>(g());
        auto d = std::make_unique<EEContext>(*c);
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 4; ++j) d->vu0.vf[1 + i][j] = ee::fpu::bits(get((i < 4 ? kBone : kInverse - 64) + i * 16 + j * 4));
        for (int i = 0; i < 4; ++i) {
            vu0::mula_bc(d->vu0, 0xE, 5, 1 + i, 0), vu0::madda_bc(d->vu0, 0xE, 6, 1 + i, 1);
            if (i < 3) vu0::madd_bc(d->vu0, 0xE, 9 + i, 7, 1 + i, 2);
            else vu0::madda_bc(d->vu0, 0xE, 7, 4, 2), vu0::madd_bc(d->vu0, 0xE, 12, 8, 0, 3);
        }
        const u32 flags = d->vu0.vf[1][3] & d->vu0.vf[5][3];
        REQUIRE(p3fes360::matrix_product(*c, out, kBone, kInverse));
        const auto near = [](u32 p, u32 q) { return std::fabs(std::bit_cast<float>(p) - std::bit_cast<float>(q)) < 0.3f; };  // of sums past 60000
        for (int i = 0; i < 12; ++i)
            for (int j = 0; j < 4; ++j) REQUIRE((j == 3 || i < 8 ? c->vu0.vf[1 + i][j] == d->vu0.vf[1 + i][j] : near(c->vu0.vf[1 + i][j], d->vu0.vf[1 + i][j])));
        for (int j = 0; j < 4; ++j) REQUIRE((j == 3 ? c->vu0.acc[j] == d->vu0.acc[j] : near(c->vu0.acc[j], d->vu0.acc[j])));
        for (int i = 0; i < 16; ++i) REQUIRE(ee::fpu::bits(get(out + i * 4)) == (i == 3 ? flags : c->vu0.vf[9 + i / 4][i % 4]));
    }
    // Keyframes: against the mix in doubles, the second turned round where the game turns it, and left alone when far apart.
    unsigned near = 0, turned = 0;
    for (int k = 0; k < 4000; ++k) {
        const u32 a = kBone + 4 * (g() % 4), b = kInverse + 4 * (g() % 4), out = kOut + 4 * (g() % 4), limit = kOut + 0x100;
        float fa[10], fb[10];
        double dot = 0, size = 0;
        for (int i = 0; i < 10; ++i) fa[i] = value() / 143, fb[i] = i < 4 ? fa[i] + value() / (k % 2 ? 1430 : 143) : value();
        if (k % 3 == 0)
            for (int i = 0; i < 4; ++i) fb[i] = -fb[i];
        for (int i = 0; i < 4; ++i) dot += double(fa[i]) * fb[i], size += double(fa[i]) * fa[i];
        for (int i = 0; i < 10; ++i) put(a + 8 + i * 4, ee::fpu::bits(fa[i])), put(b + 8 + i * 4, ee::fpu::bits(fb[i])), put(out + 8 + i * 4, 0x12345678u);
        put(out + 48, 0xCAFEF00Du), put(out + 4, 0xCAFEF00Du);
        const float least = static_cast<float>(size * 0.8), t = static_cast<float>(g() % 1001) / 1000;
        put(limit, ee::fpu::bits(least));
        c->fpr[12] = ee::fpu::bits(t);
        if (std::fabs(std::fabs(dot) - least) < 1e-4 * size) continue;
        const bool mixed = p3fes360::frame_mix(*c, out, a, b, limit);
        REQUIRE(mixed == (std::fabs(dot) >= least));
        REQUIRE((ee::fpu::bits(get(out + 4)) == 0xCAFEF00Du && ee::fpu::bits(get(out + 48)) == 0xCAFEF00Du));
        const bool turn = mixed && dot < 0;
        near += mixed, turned += turn;
        for (int i = 0; i < 10; ++i) {
            const double y = turn && i < 4 ? -double(fb[i]) : fb[i];
            REQUIRE(get(b + 8 + i * 4) == static_cast<float>(y));
            REQUIRE(get(a + 8 + i * 4) == fa[i]);
            if (mixed) REQUIRE(std::fabs(get(out + 8 + i * 4) - (fa[i] + t * (y - fa[i]))) < 1e-4);
        }
    }
    CHECK(near > 500);
    CHECK(turned > 100);
    // Many at one go: the bytes that one at a time leaves, up to the first that is the game's and but for the last.
    const u32 kMany = 0x120000, kMany2 = 0x130000, kTo = 0x140000, kTo2 = 0x150000;
    const auto same = [&](u32 p, u32 q, u32 bytes) { return std::memcmp(c->memory->ram_ptr(p, bytes), c->memory->ram_ptr(q, bytes), bytes) == 0; };
    for (int k = 0; k < 400; ++k) {
        const u32 count = 1 + g() % 40, odd = k % 4 == 0 ? g() % count : count;
        const bool world = k & 1;
        for (u32 i = 0; i < count * 16; ++i) put(kMany + i * 4, ee::fpu::bits(value())), put(kMany2 + i * 4, ee::fpu::bits(value()));
        for (u32 i = 0; i < (count + 1) * 16; ++i) put(kTo + i * 4, 0xCAFEF00Du), put(kTo2 + i * 4, 0xCAFEF00Du);
        if (odd < count) put((k & 4 ? kMany : kMany2) + odd * 64 + 16 * (g() % 4) + 4 * (g() % 3), 0x7FC00000u);
        put(kMany + 12, 3), put(kMany2 + 12, 3);
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) c->vu0.vf[13 + i][j] = ee::fpu::bits(value());
        const u32 done = p3fes360::skin_bones(*c, kMany, kMany2, kTo, kTo + count * 64, world);
        REQUIRE(done == std::min(odd, count - 1));
        for (u32 i = 0; i < done; ++i) REQUIRE(p3fes360::skin_step(*c, kMany + i * 64, kMany2 + i * 64, kTo2 + i * 64, world));
        REQUIRE(same(kTo, kTo2, (count + 1) * 64));
    }
    CHECK(p3fes360::skin_bones(*c, kMany, kMany2, kMany + 64, kMany + 64 * 9, false) == 0);  // onto its own
    CHECK(p3fes360::skin_bones(*c, kMany, kMany2, kTo, kTo + 100, false) == 0);
    // The keys of RpHAnim, packed and plain, against the same in doubles; one at a time gives the bytes that many do.
    unsigned far_ones = 0, turned_ones = 0;
    for (int k = 0; k < 3000; ++k) {
        const bool packed = k & 1;
        const u32 count = 1 + g() % 9, size = 36 + 4 * (g() % 3), bytes = packed ? 24 : 36, custom = 0x160000, odd = k % 16 < 2 ? g() % count : count;
        const float time = static_cast<float>(g() % 3000) / 100;
        c->fpr[12] = ee::fpu::bits(time);
        float of[6];
        for (int i = 0; i < 6; ++i) of[i] = k % 5 ? value() : 0, put(custom + i * 4, ee::fpu::bits(of[i]));
        std::vector<std::array<double, 7>> want(count);
        for (u32 n = 0; n < count; ++n) {
            const u32 a = kMany + n * bytes, b = kMany2 + n * bytes;
            const float before = static_cast<float>(g() % 100) / 100, after = static_cast<float>(1 + g() % 100) / 100, ta = time - before, tb = time + after;
            put(a + 4, ee::fpu::bits(ta)), put(b + 4, ee::fpu::bits(n == odd ? ta : tb));
            double q[2][4], v[2][3], size2[2] = {}, dot = 0;
            const double spread = k % 3 == 0 ? 2 : k % 3 == 1 ? 0.3 : 0.02;
            for (int i = 0; i < 4; ++i) q[0][i] = value() / 143, q[1][i] = q[0][i] + spread * value() / 143;
            for (int e = 0; e < 2; ++e)
                for (int i = 0; i < 4; ++i) size2[e] += q[e][i] * q[e][i];
            const bool turn = g() % 2;
            for (int e = 0; e < 2; ++e)
                for (int i = 0; i < 7; ++i) {
                    float x = static_cast<float>(i < 4 ? q[e][i] / std::sqrt(size2[e]) * (e && turn ? -1 : 1) : value() / 143);
                    if (g() % 16 == 0 && i >= 4) x = 0;
                    if (packed) {
                        u32 h = 0;
                        const u32 w = ee::fpu::bits(x);
                        if ((w & 0x7FFFFFFFu) >= 0x38000000u) h = (((w & 0x7FFFFFFFu) - 0x38000000u) >> 12) | (w >> 31 << 15);
                        else h = w >> 31 << 15;
                        x = h & 0x7FFF ? std::bit_cast<float>(((h & 0x8000) << 16) | (((h & 0x7800) << 12) + 0x38000000u) | ((h & 0x7FF) << 12)) : 0.0f;
                        mem->main_ram()[(e ? b : a) + 8 + i * 2] = static_cast<u8>(h), mem->main_ram()[(e ? b : a) + 9 + i * 2] = static_cast<u8>(h >> 8);
                    } else {
                        put((e ? b : a) + 8 + i * 4, ee::fpu::bits(x));
                    }
                    (i < 4 ? q[e][i] : v[e][i - 4]) = x;
                }
            const double t = (double(time) - ta) / (double(tb) - ta);
            for (int i = 0; i < 4; ++i) dot += q[0][i] * q[1][i];
            double sa = 1 - t, sb = t;
            const double x = std::fabs(dot);
            if (std::fabs(x - 0.99900001) < 1e-5) sa = sb = NAN;  // either will do
            else if (x < 0.99900001) sa = std::sin((1 - t) * std::acos(x)) / std::sin(std::acos(x)), sb = std::sin(t * std::acos(x)) / std::sin(std::acos(x)), ++far_ones;
            for (int i = 0; i < 4; ++i) want[n][i] = sa * q[0][i] + (dot < 0 ? -sb : sb) * q[1][i];
            for (int i = 0; i < 3; ++i) want[n][4 + i] = (v[0][i] + t * (v[1][i] - v[0][i])) * (packed ? of[3 + i] : 1) + (packed ? of[i] : 0);
            turned_ones += dot < 0;
            for (u32 to : {kTo, kTo2}) {
                put(to + n * size, a), put(to + n * size + 4, b);
                for (u32 i = 2; i < size / 4; ++i) put(to + n * size + i * 4, 0xCAFEF00Du);
            }
        }
        put(kTo + count * size, 0xCAFEF00Du);
        u32 cycles = 0, each = 0;
        // One at a time first: it turns the plain ones, and what is turned already gives the same.
        // What the frame begins with is another's keys: a new animation is set before its keys are noted there.
        for (u32 n = 0; n < count; ++n) {
            const u32 at = kTo2 + n * size, other = (n + 1) % count;
            put(at, kMany + other * bytes), put(at + 4, kMany2 + other * bytes);
            REQUIRE(p3fes360::key_frame(*c, at, kMany + n * bytes, kMany2 + n * bytes, custom, packed, each) == (n != odd));
            put(at, kMany + n * bytes), put(at + 4, kMany2 + n * bytes);
        }
        const u32 done = p3fes360::key_frames(*c, kTo, size, count, custom, packed, cycles);
        REQUIRE(done == (odd == count ? count : odd / 4 * 4));
        REQUIRE(cycles >= 78 * done);
        REQUIRE(same(kTo, kTo2, done * size));
        for (u32 n = 0; n < done; ++n)
            for (int i = 0; i < 7; ++i)
                if (!std::isnan(want[n][i])) REQUIRE(std::fabs(get(kTo + n * size + 8 + i * 4) - want[n][i]) < (i < 4 ? 3e-6 : 1e-4));
        for (u32 i = done * size; i < count * size + 4; i += 4)
            if (i >= count * size || i % size >= 8) REQUIRE(ee::fpu::bits(get(kTo + i)) == 0xCAFEF00Du);
        // Its matrix.
        if (!done) continue;
        for (int i = 0; i < 17; ++i) put(kBone + i * 4, 0xCAFEF00Du);
        REQUIRE(p3fes360::frame_matrix(*c, kBone, kTo));
        const double q0 = get(kTo + 8), q1 = get(kTo + 12), q2 = get(kTo + 16), w = get(kTo + 20);
        const double m[9] = {1 - 2 * (q1 * q1 + q2 * q2), 2 * (q0 * q1 + w * q2), 2 * (q2 * q0 - w * q1), 2 * (q0 * q1 - w * q2), 1 - 2 * (q0 * q0 + q2 * q2),
                             2 * (q1 * q2 + w * q0), 2 * (q2 * q0 + w * q1), 2 * (q1 * q2 - w * q0), 1 - 2 * (q0 * q0 + q1 * q1)};
        for (int i = 0; i < 9; ++i) REQUIRE(std::fabs(get(kBone + i / 3 * 16 + i % 3 * 4) - m[i]) < 2e-6);
        REQUIRE(same(kBone + 48, kTo + 24, 12));
        REQUIRE(ee::fpu::bits(get(kBone + 12)) == 3);
        for (int i : {28, 44, 60, 64}) REQUIRE(ee::fpu::bits(get(kBone + i)) == 0xCAFEF00Du);
    }
    CHECK(far_ones > 1000);
    CHECK(turned_ones > 1000);
    for (int i = 0; i < 24; ++i) put(kTo + i * 4, 0xCAFEF00Du), put(kMany + i * 4, static_cast<u32>(g()));
    REQUIRE(p3fes360::matrix_copy(*c, kTo, kMany));
    CHECK(same(kTo, kMany, 64));
    CHECK(ee::fpu::bits(get(kTo + 64)) == 0xCAFEF00Du);
    CHECK_FALSE(p3fes360::matrix_copy(*c, kMany + 16, kMany));
    CHECK_FALSE(p3fes360::matrix_copy(*c, kTo + 4, kMany));

    put(kBone, 0x7F800001u);  // no ordinary number: left to the game's instructions
    CHECK_FALSE(p3fes360::skin_step(*c, kBone, kInverse, kOut, true));
    CHECK_FALSE(p3fes360::matrix_product(*c, kOut, kBone, kInverse));
    CHECK_FALSE(p3fes360::skin_step(*c, EEMemory::kMainRamSize - 16, kInverse, kOut, true));
}

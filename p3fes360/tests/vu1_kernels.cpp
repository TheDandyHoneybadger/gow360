// The arithmetic of compat/vu1/vu1_aot_rt.h as the game gets it, against the interpreter's, which truncates.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "vu1_aot_rt.h"

#include <cmath>
#include <memory>
#include <random>

using namespace p3fes;
using namespace p3fes::vu1;
using namespace p3fes::vu1::sem;
namespace a = p3fes::vu1::aot;

namespace {

u32 word(std::mt19937& g) {
    const u32 r = static_cast<u32>(g());
    switch (g() % 12) {
    case 0: return r & 0x80000000u;
    case 1: return r & 0x807FFFFFu;
    case 2: return r | 0x7F800000u;
    case 3: return r;
    case 4: return (r & 0x8000001Fu) | 0x3F800000u;
    default: return (r & 0x80FFFFFFu) | ((0x38u + g() % 14) << 23);
    }
}
bool wild(u32 x) { return (x & 0x7F800000u) == 0x7F800000u; }
bool zero(u32 x) { return !(x & 0x7F800000u); }
// Within one unit in the last place of the largest of the values that went in.
bool close(u32 got, u32 want, u32 x = 0, u32 y = 0) {
    if (got == want || (zero(got) && zero(want))) return true;
    if (wild(got) || wild(want)) return ((got ^ want) & 0x7F000000u) == 0;  // at the edge one overflows, the other does not
    const double m = std::fmax(std::fabs(u2f(want)), std::fmax(wild(x) ? 0 : std::fabs(u2f(x)), wild(y) ? 0 : std::fabs(u2f(y))));
    return std::fabs(double{u2f(got)} - u2f(want)) <= std::fmax(m * 0x1.1p-22, 0x1p-125);
}

} // namespace

TEST_CASE("each operation is the interpreter's but for the last bit") {
    std::mt19937 g(5);
    const a::CsrScope csr;
    u64 bad[8] = {}, exact_bad = 0;
    for (int k = 0; k < 300000; ++k) {
        a::V x, y, c;
        for (int i = 0; i < 4; ++i) x[i] = word(g), y[i] = word(g), c[i] = word(g);
        if (k % 8 < 5)  // mostly nothing special, as in the game
            for (int i = 0; i < 4; ++i)
                for (a::V* v : {&x, &y, &c}) (*v)[i] = ((*v)[i] & 0x80FFFFFFu) | ((0x38u + g() % 14) << 23);
        u32 o = 0;
        const a::V mul = a::vmul<15u>(x, y, o, 0), add = a::vadd<15u>(x, y, o, 0), sub = a::vsub<15u>(x, y, o, 0);
        const a::V madd = a::vmadd<15u>(c, x, y, o, 0), msub = a::vmsub<15u>(c, x, y, o, 0);
        const a::V only_y = a::vmul<4u>(x, y, o, 0);
        const a::V itof0 = a::vitof<0>(x), itof4 = a::vitof<4>(x), itof15 = a::vitof<15>(x);
        const a::V hi = a::vmax(x, y), lo = a::vmin(x, y), f0 = a::vftoi<0>(x), f4 = a::vftoi<4>(x), f12 = a::vftoi<12>(x), f15 = a::vftoi<15>(x);
        bool large = false;
        for (int i = 0; i < 4; ++i) {
            const u32 p = fp::mul(x[i], y[i]), ma = fp::add(c[i], p), ms = fp::sub(c[i], p), s = fp::add(x[i], y[i]), d = fp::sub(x[i], y[i]);
            bad[0] += !close(mul[i], p);
            bad[1] += !close(add[i], s, x[i], y[i]);
            bad[2] += !close(sub[i], d, x[i], y[i]);
            bad[3] += !close(madd[i], ma, c[i], p);
            bad[4] += !close(msub[i], ms, c[i], p);
            bad[5] += !close(itof0[i], fp::from_fixed(static_cast<s32>(x[i]), 0)) || !close(itof4[i], fp::from_fixed(static_cast<s32>(x[i]), 4)) ||
                      !close(itof15[i], fp::from_fixed(static_cast<s32>(x[i]), 15));
            exact_bad += hi[i] != fp::max(x[i], y[i]) || lo[i] != fp::min(x[i], y[i]) || f0[i] != fp::to_fixed(x[i], 0) || f4[i] != fp::to_fixed(x[i], 4) ||
                         f12[i] != fp::to_fixed(x[i], 12) || f15[i] != fp::to_fixed(x[i], 15);
            for (u32 v : {p, ma, ms, s, d}) large |= (v & fp::kAbs) >= 0x7F700000u;
        }
        bad[6] += !close(only_y[1], fp::mul(x[1], y[1]));
        if (!large) bad[7] += o != 0;  // no overflow, no sticky bit
    }
    for (u64 b : bad) CHECK(b == 0);
    CHECK(exact_bad == 0);
}

TEST_CASE("a cross product of equal products is zero, and flags see it") {
    std::mt19937 g(6);
    const a::CsrScope csr;
    for (int k = 0; k < 20000; ++k) {
        a::V x;
        for (int i = 0; i < 4; ++i) x[i] = f2u(static_cast<float>(static_cast<int>(g() % 20001) - 10000) / 77.0f);
        u32 o = 0;
        const a::V acc = a::vmul<14u>(a::yzx(x), a::zxy(x), o, 0), r = a::vmsub<14u>(acc, a::yzx(x), a::zxy(x), o, 0);
        REQUIRE((a::mac_of(r, 14u) & 0xFu) == 0xEu);
    }
}

TEST_CASE("DIV and RSQRT") {
    std::mt19937 g(7);
    const a::CsrScope csr;
    const auto s = std::make_unique<VU1State>();
    u64 bad = 0, flags = 0;
    for (int k = 0; k < 300000; ++k) {
        const u32 n = word(g), d = word(g);
        a::Q q;
        const a::V x = {1, n, 2, 3}, y = {4, 5, 6, d};
        a::div_q<1, 3>(*s, q, 10, x, y, 7);
        const fp::Result div = fp::div(n, d);
        bad += !close(q.next[0], div.value) || q.next[2] != q.next[0] || q.ready != 17 || !q.pending[0];
        flags += ((s->status & 0x20u) != 0) != div.invalid;
        a::rsqrt_q<1, 3>(*s, q, 10, x, y, 13);
        const fp::Result root = fp::rsqrt(n, d);
        bad += !close(q.next[0], root.value) || q.ready != 23;
        flags += ((s->status & 0x20u) != 0) != root.invalid;
    }
    CHECK(bad == 0);
    CHECK(flags == 0);
}

TEST_CASE("a fast block's operations are the careful one's, or it is done again") {
    std::mt19937 g(8);
    const a::CsrScope csr;
    const auto s = std::make_unique<VU1State>();
    u64 bad = 0, again = 0, needless = 0;
    for (int k = 0; k < 300000; ++k) {
        a::V x, y, c;
        for (int i = 0; i < 4; ++i) x[i] = word(g), y[i] = word(g), c[i] = word(g);
        if (k % 8)
            for (int i = 0; i < 4; ++i)
                for (a::V* v : {&x, &y, &c}) (*v)[i] = ((*v)[i] & 0x80FFFFFFu) | ((0x38u + g() % 14) << 23);
        a::Guard<false> h(*s);
        const auto both = [&](auto&& op) {
            a::Guard<true> f(*s);
            f.begin(*s, x);
            const u64 slow = detail::g_aot_slow_ops;
            const a::V fast = op(f), careful = op(h);
            if (f.bad()) {
                ++again;
                needless += detail::g_aot_slow_ops == slow;
                return;
            }
            for (int i = 0; i < 4; ++i) bad += fast[i] != careful[i];
        };
        both([&](auto& z) { return a::vmul<15u>(x, y, z, 0); });
        both([&](auto& z) { return a::vadd<15u>(x, y, z, 0); });
        both([&](auto& z) { return a::vsub<15u>(x, y, z, 0); });
        both([&](auto& z) { return a::vmadd<15u>(c, x, y, z, 0); });
        both([&](auto& z) { return a::vmsub<15u>(c, x, y, z, 0); });
        both([&](auto& z) { return a::vmul<4u>(x, y, z, 0) & a::dmask<4u>(); });
        const u64 before = again;
        both([&](auto& z) { a::Q q; a::div_q<1, 3>(z, *s, q, 10, x, y, 7); return q.next; });
        both([&](auto& z) { a::Q q; a::rsqrt_q<1, 3>(z, *s, q, 10, x, y & 0x7FFFFFFFu, 13); return q.next; });
        needless -= again - before;  // a division counts no slow operation
    }
    CHECK(bad == 0);
    CHECK(needless == 0);
    CHECK(again > 1000);
}

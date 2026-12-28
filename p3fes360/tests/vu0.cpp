// compat/vu0.cpp against the decomp's own arithmetic, bit for bit.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "p3fes/ee/vu0.h"
#include "p3fes_recomp_rt.h"

#include <cstring>
#include <memory>
#include <random>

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

// overlay/p3fes360/unpack.h against the rules, an element at a time.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "p3fes360/unpack.h"

#include <random>
#include <vector>

using namespace p3fes360;

namespace {
std::uint32_t element(const unsigned char* p, unsigned bytes, bool usn) {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < bytes; ++i) v |= std::uint32_t{p[i]} << (8 * i);
    if (!usn && bytes < 4 && (v >> (8 * bytes - 1))) v |= ~0u << (8 * bytes);
    return v;
}

template <unsigned Comps, unsigned Bytes, bool Usn>
void check(std::mt19937& g) {
    for (int k = 0; k < 400; ++k) {
        const std::uint32_t num = 1 + g() % 40, addr = g() % 1100, wl = g() % 4, cl = wl + g() % 3, mode = g() % 3;
        std::vector<std::uint8_t> from(num * Comps * Bytes + 3), mem(16384 + 16), want;
        for (auto& b : from) b = static_cast<std::uint8_t>(g());
        for (auto& b : mem) b = static_cast<std::uint8_t>(g());
        std::uint8_t* const data = mem.data() + (-reinterpret_cast<std::uintptr_t>(mem.data()) & 15u);
        want.assign(data, data + 16384);
        const std::uint8_t* const src = from.data() + g() % 4;
        std::uint32_t row[4] = {static_cast<std::uint32_t>(g()), static_cast<std::uint32_t>(g()), 7, ~0u}, r[4];
        std::memcpy(r, row, 16);
        std::uint32_t at = addr, cyc = 0;
        for (std::uint32_t n = 0; n < num; ++n) {
            for (unsigned j = 0; j < 4; ++j) {
                const unsigned c = Comps == 1 ? 0 : Comps == 2 ? j % 2 : j;
                std::uint32_t v = c < Comps ? element(src + (n * Comps + c) * Bytes, Bytes, Usn) : 0;
                if (mode) v += r[j];
                if (mode == 2) r[j] = v;
                for (unsigned b = 0; b < 4; ++b) want[(at & 1023) * 16 + j * 4 + b] = static_cast<std::uint8_t>(v >> (8 * b));
            }
            ++at;
            if (++cyc >= wl && wl) at += cl - wl, cyc = 0;
        }
        const bool registers_only = k % 16 == 0;
        std::vector<std::uint8_t> before(data, data + 16384);
        unpack<Comps, Bytes, Usn>(num, addr, cl, wl, mode, src, registers_only ? nullptr : data, row);
        REQUIRE(std::memcmp(row, r, 16) == 0);
        REQUIRE(std::memcmp(data, registers_only ? before.data() : want.data(), 16384) == 0);
    }
}
template <unsigned Comps>
void all(std::mt19937& g) {
    check<Comps, 4, false>(g), check<Comps, 2, false>(g), check<Comps, 2, true>(g), check<Comps, 1, false>(g), check<Comps, 1, true>(g);
}
} // namespace

TEST_CASE("UNPACK writes what the element loop writes") {
    std::mt19937 g(3);
    all<1>(g), all<2>(g), all<3>(g), all<4>(g);
}

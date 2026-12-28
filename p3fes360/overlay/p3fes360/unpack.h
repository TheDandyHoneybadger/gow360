// VIF1's UNPACK of whole vectors: `num` vectors of `Comps` elements of `Bytes` bytes, from little-endian bytes to VU1's
// data memory, as unpack_fast of the decomp's vif1.cpp does an element at a time.
#pragma once

#include "vec.h"
#include "words.h"

namespace p3fes360 {

namespace unpack_detail {
template <unsigned Comps, unsigned Bytes>
constexpr vec::U16 order() {  // puts each element at the top of its lane; one goes to all lanes, two go twice
    vec::U16 m{};
    for (unsigned i = 0; i < 16; ++i) {
        const unsigned lane = i / 4, comp = Comps == 1 ? 0 : Comps == 2 ? lane % 2 : lane;
        const unsigned from_top = kBigEndianHost ? i % 4 : 3 - i % 4;  // 0: the lane's most significant byte
        const unsigned byte = from_top < Bytes ? Bytes - 1 - from_top : 0;
        m[i] = static_cast<std::uint8_t>((comp * Bytes + byte) & 15);
    }
    return m;
}
} // namespace unpack_detail

template <unsigned Comps, unsigned Bytes, bool Usn>
void unpack(std::uint32_t num, std::uint32_t addr, std::uint32_t cl, std::uint32_t wl, std::uint32_t mode, const std::uint8_t* src,
            std::uint8_t* mem, std::uint32_t row[4]) {
    using namespace vec;
    constexpr unsigned kStep = Comps * Bytes;
    const U16 order = unpack_detail::order<Comps, Bytes>();
    const U4 lanes = {~0u, ~0u, ~0u, Comps == 3 ? 0u : ~0u}, by = {32 - 8 * Bytes, 32 - 8 * Bytes, 32 - 8 * Bytes, 32 - 8 * Bytes};
    U4 r;
    std::memcpy(&r, row, 16);
    const U4 add = mode ? r : U4{};
    const std::uint8_t* const end = src + std::size_t{num} * kStep;
    std::uint32_t cyc = 0;
    for (; src != end; src += kStep) {
        U16 raw;
        if (end - src >= 16) {
            raw = load16(src);
        } else {
            alignas(16) std::uint8_t last[16] = {};
            std::memcpy(last, src, static_cast<std::size_t>(end - src));
            raw = load16(last);
        }
        U4 v = (U4)__builtin_shuffle(raw, order);
        if constexpr (Bytes != 4) v = Usn ? v >> by : (U4)((I4)v >> (I4)by);
        if constexpr (Comps == 3) v &= lanes;
        if (mode == 2) v = r += v;
        else v += add;
        if (mem) {
            U16 out = (U16)v;
            if constexpr (kBigEndianHost) out = __builtin_shufflevector(out, out, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
            store16(mem + (addr & 1023u) * 16u, out);
        }
        ++addr;
        if (++cyc >= wl && wl != 0) {
            addr += cl - wl;
            cyc = 0;
        }
    }
    if (mode == 2) std::memcpy(row, &r, 16);
}

} // namespace p3fes360

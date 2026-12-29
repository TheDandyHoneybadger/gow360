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

// Four vectors of 32-bit numbers. (Of bytes the same is slower than one at a time: more to permute, and Xenia is slow at it.)
template <unsigned Comps>
P3_VEC void four(const std::uint8_t* src, vec::U16 (&v)[4]) {
    using namespace vec;
    const U4 a = (U4)load16(src);
    if constexpr (Comps == 4) {
        v[0] = (U16)a, v[1] = load16(src + 16), v[2] = load16(src + 32), v[3] = load16(src + 48);
    } else if constexpr (Comps == 3) {
        const U4 b = (U4)load16(src + 16), c = (U4)load16(src + 32), xyz = {~0u, ~0u, ~0u, 0u};
        v[0] = (U16)(a & xyz);
        v[1] = (U16)(__builtin_shufflevector(a, b, 3, 4, 5, 6) & xyz);
        v[2] = (U16)(__builtin_shufflevector(b, c, 2, 3, 4, 5) & xyz);
        v[3] = (U16)(__builtin_shufflevector(c, c, 1, 2, 3, 0) & xyz);
    } else if constexpr (Comps == 2) {
        const U4 b = (U4)load16(src + 16);
        v[0] = (U16)__builtin_shufflevector(a, a, 0, 1, 0, 1), v[1] = (U16)__builtin_shufflevector(a, a, 2, 3, 2, 3);
        v[2] = (U16)__builtin_shufflevector(b, b, 0, 1, 0, 1), v[3] = (U16)__builtin_shufflevector(b, b, 2, 3, 2, 3);
    }
}
} // namespace unpack_detail

template <unsigned Comps, unsigned Bytes, bool Usn>
void unpack(std::uint32_t num, std::uint32_t addr, std::uint32_t cl, std::uint32_t wl, std::uint32_t mode, const std::uint8_t* src,
            std::uint8_t* mem, std::uint32_t row[4]) {
    using namespace vec;
    constexpr unsigned kStep = Comps * Bytes;
    // As a model's vertices come: nothing added, to places evenly apart.
    if constexpr (Bytes == 4 && Comps > 1) {
        if (mem && mode == 0 && (wl == 1 || wl == cl)) {
            const std::uint32_t apart = wl == 1 ? cl : 1;
            U16 v[4];
            while (num) {
                const std::uint32_t n = num < 4 ? num : 4;
                alignas(16) std::uint8_t last[4 * kStep + 16];
                const bool whole = num >= 4;
                if (!whole) std::memcpy(last, src, std::size_t{n} * kStep);
                unpack_detail::four<Comps>(whole ? src : last, v);
                for (std::uint32_t i = 0; i < n; ++i, addr += apart) *reinterpret_cast<U16*>(mem + (addr & 1023u) * 16u) = v[i];
                src += std::size_t{n} * kStep;
                num -= n;
            }
            return;
        }
    }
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

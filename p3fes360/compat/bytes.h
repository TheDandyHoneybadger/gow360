// Whole stretches of memory, by vectors.
#pragma once

#include "vec.h"

#include <cstddef>

namespace p3fes360 {

inline bool same_8(const std::uint8_t* a, const std::uint8_t* b) {
    std::uint64_t x, y;
    std::memcpy(&x, a, 8), std::memcpy(&y, b, 8);
    return x == y;
}

inline bool same_bytes(const std::uint8_t* a, const std::uint8_t* b, std::size_t n) {
    using namespace vec;
    const auto differ = [](U16 v) {
#if defined(__ALTIVEC__)
        return static_cast<bool>(vec_any_ne((__vector unsigned int)v, (__vector unsigned int)U4{}));
#elif defined(__SSE2__)
        return _mm_movemask_epi8(_mm_cmpeq_epi8((__m128i)v, _mm_setzero_si128())) != 0xFFFF;
#else
        const U4 w = (U4)v;
        return (w[0] | w[1] | w[2] | w[3]) != 0;
#endif
    };
    for (; n >= 64; a += 64, b += 64, n -= 64)
        if (differ((load16(a) ^ load16(b)) | (load16(a + 16) ^ load16(b + 16)) | (load16(a + 32) ^ load16(b + 32)) | (load16(a + 48) ^ load16(b + 48))))
            return false;
    return std::memcmp(a, b, n) == 0;
}

// A number to tell stretches apart by before they are compared; `n` is a multiple of 8.
inline std::uint64_t sum_of(const std::uint8_t* p, std::size_t n) {
    using namespace vec;
    U4 h[4] = {{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}, {13, 14, 15, 16}};
    const U4 five = {5, 5, 5, 5};
    const auto turn = [&](U4 v) {
#if defined(__ALTIVEC__)
        return (U4)vec_rl((__vector unsigned int)v, (__vector unsigned int)five);
#else
        return (v << five) | (v >> (32u - five));
#endif
    };
    for (; n >= 64; p += 64, n -= 64)
        for (int k = 0; k < 4; ++k) h[k] = turn(h[k]) + (U4)load16(p + k * 16);
    for (; n >= 8; p += 8, n -= 8) {
        std::uint32_t w[2];
        std::memcpy(w, p, 8);
        h[0] = turn(h[0]) + U4{w[0], w[1], w[0], w[1]};
    }
    const U4 all = turn(turn(turn(h[0]) + h[1]) + h[2]) + h[3];
    return (std::uint64_t{all[0] ^ all[2]} << 32) | (all[1] + all[3]);
}

} // namespace p3fes360

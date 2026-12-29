// Vectors of 128 bits: GCC's own types and operators, plus what they do not name, for VMX, SSE2 and neither.
// A lane's number is its place in memory, on every host.
#pragma once

#include <cstdint>
#include <cstring>

#if defined(__ALTIVEC__)
#include <altivec.h>
#undef vector
#undef pixel
#undef bool
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace p3fes360::vec {

typedef float F4 __attribute__((vector_size(16)));
typedef std::int32_t I4 __attribute__((vector_size(16)));
typedef std::uint32_t U4 __attribute__((vector_size(16)));
typedef std::int16_t I8 __attribute__((vector_size(16)));
typedef std::uint16_t U8 __attribute__((vector_size(16)));
typedef std::uint8_t U16 __attribute__((vector_size(16)));

#define P3_VEC inline __attribute__((always_inline))

// Unaligned bytes. The console's vector loads drop an address's low bits, so there it is two loads and a permute.
P3_VEC U16 load16(const std::uint8_t* p) {
#if defined(__ALTIVEC__)
    return (U16)vec_perm(vec_ld(0, p), vec_ld(15, p), vec_lvsl(0, p));
#else
    U16 v;
    std::memcpy(&v, p, 16);
    return v;
#endif
}
// Eight bytes, in lanes 0 to 7; the others hold anything.
P3_VEC U16 load8(const std::uint8_t* p) {
#if defined(__ALTIVEC__)
    return (U16)vec_perm(vec_ld(0, p), vec_ld(7, p), vec_lvsl(0, p));
#else
    U16 v = {};
    std::memcpy(&v, p, 8);
    return v;
#endif
}
// Whole vectors from one aligned place to another.
P3_VEC void copy(void* to, const void* from, std::size_t bytes) {
    U16* const t = static_cast<U16*>(to);
    const U16* const f = static_cast<const U16*>(from);
    for (std::size_t i = 0; i < bytes / 16; ++i) t[i] = f[i];
}
P3_VEC void store16(std::uint8_t* p, U16 v) {
#if defined(__ALTIVEC__)
    if ((reinterpret_cast<std::uintptr_t>(p) & 15u) == 0) {
        vec_st((__vector unsigned char)v, 0, p);
        return;
    }
#endif
    std::memcpy(p, &v, 16);
}
// The same to a place that is a multiple of 4, but for the first `From` words.
template <int From = 0>
P3_VEC void store_words(std::uint8_t* p, U16 v) {
#if defined(__ALTIVEC__)
    const auto w = (__vector unsigned int)vec_perm((__vector unsigned char)v, (__vector unsigned char)v, vec_lvsr(0, p));
    for (int i = From * 4; i < 16; i += 4) vec_ste(w, i, reinterpret_cast<unsigned*>(p));
#else
    std::memcpy(p + From * 4, reinterpret_cast<const char*>(&v) + From * 4, 16 - From * 4);
#endif
}
P3_VEC void store8(std::uint8_t* p, U16 v) {
#if defined(__ALTIVEC__)
    if ((reinterpret_cast<std::uintptr_t>(p) & 7u) == 0) {
        const auto w = (__vector unsigned int)__builtin_shufflevector(v, v, 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7);
        vec_ste(w, 0, reinterpret_cast<unsigned*>(p));
        vec_ste(w, 4, reinterpret_cast<unsigned*>(p));
        return;
    }
#endif
    std::memcpy(p, &v, 8);
}

P3_VEC U16 average(U16 a, U16 b) {  // (a + b + 1) >> 1
#if defined(__ALTIVEC__)
    return (U16)vec_avg((__vector unsigned char)a, (__vector unsigned char)b);
#elif defined(__SSE2__)
    return (U16)_mm_avg_epu8((__m128i)a, (__m128i)b);
#else
    U16 r;
    for (int i = 0; i < 16; ++i) r[i] = static_cast<std::uint8_t>((a[i] + b[i] + 1) >> 1);
    return r;
#endif
}
P3_VEC I8 add_sat(I8 a, I8 b) {
#if defined(__ALTIVEC__)
    return (I8)vec_adds((__vector short)a, (__vector short)b);
#elif defined(__SSE2__)
    return (I8)_mm_adds_epi16((__m128i)a, (__m128i)b);
#else
    I8 r;
    for (int i = 0; i < 8; ++i) {
        const int s = a[i] + b[i];
        r[i] = static_cast<std::int16_t>(s < -32768 ? -32768 : s > 32767 ? 32767 : s);
    }
    return r;
#endif
}
P3_VEC U16 pack_sat(I8 lo, I8 hi) {  // to 0..255; lo in lanes 0 to 7
#if defined(__ALTIVEC__)
    return (U16)vec_packsu((__vector short)lo, (__vector short)hi);
#elif defined(__SSE2__)
    return (U16)_mm_packus_epi16((__m128i)lo, (__m128i)hi);
#else
    U16 r;
    for (int i = 0; i < 16; ++i) {
        const int s = i < 8 ? lo[i] : hi[i - 8];
        r[i] = static_cast<std::uint8_t>(s < 0 ? 0 : s > 255 ? 255 : s);
    }
    return r;
#endif
}
// Lanes 0 to 7, or 8 to 15, as 16-bit values.
P3_VEC I8 low_half(U16 v) {
    if constexpr (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
        return (I8)__builtin_shufflevector(U16{}, v, 0, 16, 0, 17, 0, 18, 0, 19, 0, 20, 0, 21, 0, 22, 0, 23);
    else
        return (I8)__builtin_shufflevector(v, U16{}, 0, 16, 1, 16, 2, 16, 3, 16, 4, 16, 5, 16, 6, 16, 7, 16);
}
P3_VEC I8 high_half(U16 v) {
    if constexpr (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
        return (I8)__builtin_shufflevector(U16{}, v, 0, 24, 0, 25, 0, 26, 0, 27, 0, 28, 0, 29, 0, 30, 0, 31);
    else
        return (I8)__builtin_shufflevector(v, U16{}, 8, 24, 9, 24, 10, 24, 11, 24, 12, 24, 13, 24, 14, 24, 15, 24);
}
P3_VEC I8 narrow(I4 lo, I4 hi) {  // the low halves
    if constexpr (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
        return __builtin_shufflevector((I8)lo, (I8)hi, 1, 3, 5, 7, 9, 11, 13, 15);
    else
        return __builtin_shufflevector((I8)lo, (I8)hi, 0, 2, 4, 6, 8, 10, 12, 14);
}
P3_VEC bool any(U4 v) {  // is there a bit set?
#if defined(__ALTIVEC__)
    return vec_any_ne((__vector unsigned int)v, (__vector unsigned int)U4{});
#elif defined(__SSE2__)
    return _mm_movemask_epi8(_mm_cmpeq_epi8((__m128i)v, _mm_setzero_si128())) != 0xFFFF;
#else
    return (v[0] | v[1] | v[2] | v[3]) != 0;
#endif
}
P3_VEC F4 most_of(F4 a, F4 b) {
#if defined(__ALTIVEC__)
    return (F4)vec_max((__vector float)a, (__vector float)b);
#else
    return a > b ? a : b;
#endif
}
P3_VEC F4 least_of(F4 a, F4 b) {
#if defined(__ALTIVEC__)
    return (F4)vec_min((__vector float)a, (__vector float)b);
#else
    return a < b ? a : b;
#endif
}
P3_VEC F4 splat(float f) { return F4{f, f, f, f}; }

} // namespace p3fes360::vec

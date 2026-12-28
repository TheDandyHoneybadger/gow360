// Big-endian (Xenon) replacement for the decomp's runtime/include/p3fes/ee_types.h; same names, found first on the
// include path.
//
// Registers hold native values: u64[0] is the low doubleword. On a big-endian host the narrower lanes of a native
// doubleword sit in the opposite order, so u32[i], u16[i], ... are small views that turn the guest's lane number into
// the host's. Guest RAM stays little-endian; guest_copy() converts between the two.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace p3fes {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s8 = std::int8_t;
using s16 = std::int16_t;
using s32 = std::int32_t;
using s64 = std::int64_t;
using f32 = float;
using f64 = double;

inline constexpr bool kBigEndianHost = std::endian::native == std::endian::big;

template <typename T>
struct LaneView {
    static constexpr std::size_t kFlip = kBigEndianHost ? 8 / sizeof(T) - 1 : 0;
    T raw[16 / sizeof(T)];
    constexpr T& operator[](std::size_t i) noexcept { return raw[i ^ kFlip]; }
    constexpr const T& operator[](std::size_t i) const noexcept { return raw[i ^ kFlip]; }
};

union alignas(16) u128 {
    std::uint64_t u64[2];
    std::int64_t s64[2];
    LaneView<std::uint32_t> u32;
    LaneView<std::uint16_t> u16;
    LaneView<std::uint8_t> u8;
    LaneView<std::int32_t> s32;
    LaneView<std::int16_t> s16;
    LaneView<std::int8_t> s8;
    LaneView<float> f32;

    constexpr std::uint64_t lo() const noexcept { return u64[0]; }
    constexpr std::uint64_t hi() const noexcept { return u64[1]; }
    static constexpr u128 from_u64(std::uint64_t v) noexcept {
        u128 r{};
        r.u64[0] = v;
        return r;
    }
};
static_assert(sizeof(u128) == 16 && alignof(u128) == 16);

// One value between native and guest (little-endian) byte order. A type with neither a scalar nor a quadword meaning
// has no single right answer, so it does not compile.
template <typename T>
inline T guest_swap(T v) noexcept {
    if constexpr (!kBigEndianHost || sizeof(T) == 1) {
        return v;
    } else if constexpr (std::is_same_v<T, u128>) {
        v.u64[0] = __builtin_bswap64(v.u64[0]);
        v.u64[1] = __builtin_bswap64(v.u64[1]);
        return v;
    } else {
        static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>, "guest access of a struct: do it by field");
        if constexpr (sizeof(T) == 2) return std::bit_cast<T>(__builtin_bswap16(std::bit_cast<std::uint16_t>(v)));
        else if constexpr (sizeof(T) == 4) return std::bit_cast<T>(__builtin_bswap32(std::bit_cast<std::uint32_t>(v)));
        else return std::bit_cast<T>(__builtin_bswap64(std::bit_cast<std::uint64_t>(v)));
    }
}

// Stand-in for memcpy where one side is guest bytes and the other typed values: `n` bytes are n / sizeof(T) values.
template <typename T>
inline void guest_copy(T* dst, const std::uint8_t* src, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n / sizeof(T); ++i) {
        T v;
        std::memcpy(&v, src + i * sizeof(T), sizeof(T));
        dst[i] = guest_swap(v);
    }
}
template <typename T>
    requires(!std::is_same_v<T, std::uint8_t>)
inline void guest_copy(std::uint8_t* dst, const T* src, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n / sizeof(T); ++i) {
        const T v = guest_swap(src[i]);
        std::memcpy(dst + i * sizeof(T), &v, sizeof(T));
    }
}

} // namespace p3fes

// Views the devices need of one another's data. The rule of the port: a u128 (or a u32 word of a DMA stream) is a
// native value, a run of bytes is little-endian. On a little-endian host all of these are plain casts.
//
// The converted copies live in one buffer per thread and use: a result is valid until the same function's next call
// on that thread. None of the callers re-enters itself (a DMA channel never pumps itself, kernel dmac).
#pragma once

#include "p3fes360/own.h"
#include "p3fes/ee_types.h"
#include "vec.h"

#include <span>
#include <vector>

namespace p3fes360 {

using p3fes::kBigEndianHost;
using p3fes::u128;

// `n` bytes from one place to another, the bytes of each `Unit` of them turned round.
template <unsigned Unit>
inline void turned_copy(void* to, const void* from, std::size_t n) {
    using namespace vec;
    auto* d = static_cast<std::uint8_t*>(to);
    const auto* s = static_cast<const std::uint8_t*>(from);
    const auto turn = [](U16 v) {
        if constexpr (Unit == 8) return __builtin_shufflevector(v, v, 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8);
        else return __builtin_shufflevector(v, v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    };
    for (; n >= 64; d += 64, s += 64, n -= 64) {
        const U16 a = turn(load16(s)), b = turn(load16(s + 16)), c = turn(load16(s + 32)), e = turn(load16(s + 48));
        store16(d, a), store16(d + 16, b), store16(d + 32, c), store16(d + 48, e);
    }
    for (; n >= 16; d += 16, s += 16, n -= 16) store16(d, turn(load16(s)));
    for (std::size_t i = 0; i < n; ++i) d[i] = s[i ^ (Unit - 1u)];
}

// The quadwords VIF1 is being given, when they are still bytes in the game's memory.
inline Own<const void*> g_raw_quads;

// VIF1's stream stays the bytes it is in the game's memory all the way to VU1's: most of it is vertices, which go through
// here only to be copied. What VIF1 itself reads of it, a word at a time, it reads by this.
inline std::uint32_t stream_word(std::uint32_t w) {
    if constexpr (kBigEndianHost) return __builtin_bswap32(w);
    return w;
}

// Quadwords as that stream.
inline const std::uint32_t* words_of(std::span<const u128> q) {
    if (!kBigEndianHost || q.data() == g_raw_quads.get()) return reinterpret_cast<const std::uint32_t*>(q.data());
    static Own<std::vector<u128>> bufs;  // u128 for its alignment
    auto& buf = bufs.get();
    if (buf.size() < q.size()) buf.resize(q.size());
    auto* w = reinterpret_cast<std::uint32_t*>(buf.data());
    turned_copy<8>(w, q.data(), q.size() * 16);
    return w;
}

// The other way: `n` quadwords from the stream.
inline const u128* qwords_of(const std::uint32_t* w, std::size_t n) {
    if constexpr (!kBigEndianHost) return reinterpret_cast<const u128*>(w);
    static Own<std::vector<u128>> bufs;
    auto& buf = bufs.get();
    if (buf.size() < n) buf.resize(n);
    turned_copy<8>(buf.data(), w, n * 16);
    return buf.data();
}

// One quadword to and from a host struct made of four 32-bit fields.
inline void quad_to_fields(void* dst, const u128& q) {
    const std::uint32_t w[4] = {q.u32[0], q.u32[1], q.u32[2], q.u32[3]};
    std::memcpy(dst, w, 16);
}
inline void fields_to_quad(u128& q, const void* src) {
    std::uint32_t w[4];
    std::memcpy(w, src, 16);
    for (unsigned k = 0; k < 4; ++k) q.u32[k] = w[k];
}

// The little-endian bytes of values.
template <typename T>
inline const std::uint8_t* bytes_of(const T* v, std::size_t n) {
    if constexpr (!kBigEndianHost) return reinterpret_cast<const std::uint8_t*>(v);
    static Own<std::vector<std::uint8_t>> bufs;
    auto& buf = bufs.get();
    if (buf.size() < n * sizeof(T)) buf.resize(n * sizeof(T));
    if constexpr (sizeof(T) == 4) turned_copy<4>(buf.data(), v, n * 4);
    else if constexpr (sizeof(T) == 16) turned_copy<8>(buf.data(), v, n * 16);
    else p3fes::guest_copy(buf.data(), v, n * sizeof(T));
    return buf.data();
}

// A DMA transfer between guest RAM at `ram` and a device: the device sees native quadwords, and what it writes goes
// back to RAM. `run(u128*)` returns how many quadwords it took or gave. One object a channel, as channels nest.
class DmaWindow {
public:
    template <typename Run>
    std::size_t operator()(u128* ram, std::size_t n, bool to_ram, Run&& run) {
        if constexpr (!kBigEndianHost) return run(ram);
        if (buf_.size() < n) buf_.resize(n);
        auto* bytes = reinterpret_cast<std::uint8_t*>(ram);
        turned_copy<8>(buf_.data(), bytes, n * 16);
        const std::size_t done = run(buf_.data());
        if (to_ram) turned_copy<8>(bytes, buf_.data(), (done < n ? done : n) * 16);
        return done;
    }

private:
    std::vector<u128> buf_;
};

} // namespace p3fes360

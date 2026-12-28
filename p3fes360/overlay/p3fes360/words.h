// Views the devices need of one another's data. The rule of the port: a u128 (or a u32 word of a DMA stream) is a
// native value, a run of bytes is little-endian. On a little-endian host all of these are plain casts.
//
// The converted copies live in one buffer per thread and use: a result is valid until the same function's next call
// on that thread. None of the callers re-enters itself (a DMA channel never pumps itself, kernel dmac).
#pragma once

#include "p3fes/ee_types.h"

#include <span>
#include <vector>

namespace p3fes360 {

using p3fes::kBigEndianHost;
using p3fes::u128;

// Quadwords as the stream of words VIF1 reads.
inline const std::uint32_t* words_of(std::span<const u128> q) {
    if constexpr (!kBigEndianHost) return reinterpret_cast<const std::uint32_t*>(q.data());
    static thread_local std::vector<u128> buf;  // u128 for its alignment
    if (buf.size() < q.size()) buf.resize(q.size());
    auto* w = reinterpret_cast<std::uint32_t*>(buf.data());
    for (std::size_t i = 0; i < q.size(); ++i)
        for (unsigned k = 0; k < 4; ++k) w[i * 4 + k] = q[i].u32[k];
    return w;
}

// The other way: `n` quadwords from a stream of words.
inline const u128* qwords_of(const std::uint32_t* w, std::size_t n) {
    if constexpr (!kBigEndianHost) return reinterpret_cast<const u128*>(w);
    static thread_local std::vector<u128> buf;
    if (buf.size() < n) buf.resize(n);
    for (std::size_t i = 0; i < n; ++i)
        for (unsigned k = 0; k < 4; ++k) buf[i].u32[k] = w[i * 4 + k];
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
    static thread_local std::vector<std::uint8_t> buf;
    if (buf.size() < n * sizeof(T)) buf.resize(n * sizeof(T));
    p3fes::guest_copy(buf.data(), v, n * sizeof(T));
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
        p3fes::guest_copy(buf_.data(), bytes, n * 16);
        const std::size_t done = run(buf_.data());
        if (to_ram) p3fes::guest_copy(bytes, buf_.data(), (done < n ? done : n) * 16);
        return done;
    }

private:
    std::vector<u128> buf_;
};

} // namespace p3fes360

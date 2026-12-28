// memcpy as the decomp's tests mean it: any mix of bytes, words and quadwords, in the guest's order.
#pragma once
#include "p3fes/ee_types.h"
#include <vector>

namespace p3fes360 {
template <typename T>
using ByteIfVoid = std::conditional_t<std::is_void_v<T>, std::uint8_t, T>;

template <typename D, typename S>
void test_copy(D* dst, const S* src, std::size_t n) {
    using V = ByteIfVoid<D>;
    using W = ByteIfVoid<S>;
    if (n == 0) return;
    const auto* s = static_cast<const W*>(src);
    auto* d = static_cast<V*>(dst);
    const auto round = [](std::size_t k, std::size_t of) { return (k + of - 1) / of; };
    std::vector<std::uint8_t> in(round(n, sizeof(W)) * sizeof(W)), out(round(n, sizeof(V)) * sizeof(V));
    p3fes::guest_copy(in.data(), s, in.size());
    p3fes::guest_copy(out.data(), d, out.size());  // what a partial last value keeps
    std::memcpy(out.data(), in.data(), n);
    p3fes::guest_copy(d, out.data(), out.size());
}
} // namespace p3fes360

#pragma once

// A value of each thread. The console's toolchain keeps thread_local behind a function that asks the kernel; here a
// thread finds its place in a short list by the address of its kernel object, which r13 leads to. One thread's value can
// go on to a later thread whose object is at the same address: only for what a thread sets first or that outlives it well.
#include <cstdint>

namespace p3fes360 {

#if defined(P3FES360_XENON)
inline constexpr unsigned kOwners = 24;
inline std::uint32_t g_owners[kOwners] = {};

inline std::uint32_t this_thread() noexcept {
    std::uint32_t region;
    __asm__("mr %0, 13" : "=r"(region));
    return *reinterpret_cast<const std::uint32_t*>(region + 0x100u);
}
[[gnu::noinline, gnu::cold]] inline unsigned new_owner(std::uint32_t self) noexcept {
    for (unsigned i = 0; i < kOwners; ++i) {
        std::uint32_t free = 0;
        if (__atomic_compare_exchange_n(&g_owners[i], &free, self, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) || free == self) return i;
    }
    return kOwners;
}
inline unsigned owner() noexcept {
    const std::uint32_t self = this_thread();
    for (unsigned i = 0; i < 4; ++i)
        if (g_owners[i] == self) return i;
    return new_owner(self);
}

template <class T>
class Own {
public:
    constexpr Own() = default;
    T& get() noexcept {
        const unsigned i = owner();
        if (__builtin_expect(i < kOwners, 1)) return v_[i];
        static thread_local T more{};
        return more;
    }

private:
    T v_[kOwners]{};
};
#else
template <class T>
class Own {
public:
    T& get() noexcept {
        static thread_local T v{};
        return v;
    }
};
#endif

} // namespace p3fes360

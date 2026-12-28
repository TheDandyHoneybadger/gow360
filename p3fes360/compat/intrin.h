// <intrin.h> for GCC: the few MSVC names the decomp's portable parts use.
#pragma once
#include <cstdint>
#ifndef _MSC_VER
#define __declspec(x) P3FES360_DECLSPEC_##x
#define P3FES360_DECLSPEC_noinline __attribute__((noinline))
#define P3FES360_DECLSPEC_noreturn __attribute__((noreturn))
#define _ReturnAddress() __builtin_return_address(0)
#if defined(__powerpc__)
// Only the zone profiler reads these. No CPUID: it then falls back to steady_clock.
inline std::uint64_t __rdtsc() {
    std::uint32_t hi, lo, again;
    do {
        __asm__ volatile("mftbu %0\n\tmftb %1\n\tmftbu %2" : "=r"(hi), "=r"(lo), "=r"(again));
    } while (hi != again);
    return (std::uint64_t(hi) << 32) | lo;
}
inline void __cpuid(int r[4], int) { r[0] = r[1] = r[2] = r[3] = 0; }
#else
#include <x86intrin.h>
#endif
#endif

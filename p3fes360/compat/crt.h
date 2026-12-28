// Force-included: MSVC runtime functions the decomp calls without a header of their own.
#pragma once
#ifndef _MSC_VER
#include <cstdlib>
#include <cstring>
#include <cstdio>
inline int _dupenv_s(char** out, std::size_t* len, const char* name) {
    const char* v = std::getenv(name);
    *out = v ? strdup(v) : nullptr;
    if (len) *len = v ? std::strlen(v) + 1 : 0;
    return 0;
}
#if defined(__powerpc__)
inline void _mm_pause() { __asm__ volatile("or 27,27,27"); }  // yields the hardware thread
#else
#include <immintrin.h>
#endif
#endif

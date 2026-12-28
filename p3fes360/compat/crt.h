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
#if defined(_ARCH_PPC)
inline void _mm_pause() { __asm__ volatile("or 27,27,27"); }  // yields the hardware thread
#ifdef __ALTIVEC__  // the console. Xenia skips these two, so the assembler puts what does the same in their place.
__asm__(".macro mcrf to, from\n"
        "cror 4*\\to, 4*\\from, 4*\\from\n"
        "cror 4*\\to+1, 4*\\from+1, 4*\\from+1\n"
        "cror 4*\\to+2, 4*\\from+2, 4*\\from+2\n"
        "cror 4*\\to+3, 4*\\from+3, 4*\\from+3\n"
        ".endm\n"
        ".macro rldic to, from, left, first\n"
        ".if \\first > 63-\\left\n"  // the mask wraps around
        "rldicl \\to, \\from, 0, \\first+\\left-64\n"
        "rldicl \\to, \\to, \\left, 0\n"
        ".else\n"
        "rldicl \\to, \\from, \\left, \\first\n"
        "rldicr \\to, \\to, 0, 63-\\left\n"
        ".endif\n"
        ".endm");
#endif
#else
#include <immintrin.h>
#endif
#endif

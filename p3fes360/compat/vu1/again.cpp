// What a careful block of a compiled VU1 program calls for a result out of the range of floats (vu1_aot_rt.h, `far`). It
// leaves every register but v2 as it was, also those a function may lose: the vectors up to v19, r0 and r3 to r12.
#include "vu1_aot_rt.h"

#if defined(__ALTIVEC__)
using namespace p3fes;
using namespace p3fes::vu1::aot;

extern "C" __attribute__((used)) V p3fes360_vu1_do_again(V acc, V a, V b, u32 what, u32* status) {
    const u32 op = what & 15u, dest = (what >> 4) & 15u;
    if (op >= kDiv) return do_q_again(op == kRsqrt, a[0], b[0], *status);
    return what & 0x100u ? do_again<true>(static_cast<Op>(op), dest, acc, a, b, *status) : do_again<false>(static_cast<Op>(op), dest, acc, a, b, *status);
}

// The link register goes into this frame and not the caller's, who may have none. 16: r0, r3 to r12; 112: v0, v1, v3 to v19.
#define P3_GPRS(X) X(0, 16) X(3, 24) X(4, 32) X(5, 40) X(6, 48) X(7, 56) X(8, 64) X(9, 72) X(10, 80) X(11, 88) X(12, 96)
#define P3_VECS(X) \
    X(0, 112) X(1, 128) X(3, 144) X(4, 160) X(5, 176) X(6, 192) X(7, 208) X(8, 224) X(9, 240) X(10, 256) X(11, 272) X(12, 288) \
    X(13, 304) X(14, 320) X(15, 336) X(16, 352) X(17, 368) X(18, 384) X(19, 400)
#if defined(__powerpc64__) || defined(_ARCH_PPC64)
#define P3_ST "std "
#define P3_LD "ld "
#else
#define P3_ST "stw "
#define P3_LD "lwz "
#endif
#define P3_SAVE(r, at) P3_ST #r "," #at "(1)\n\t"
#define P3_BACK(r, at) P3_LD #r "," #at "(1)\n\t"
#define P3_SAVE_V(v, at) "li 11," #at "\n\tstvx " #v ",11,1\n\t"
#define P3_BACK_V(v, at) "li 11," #at "\n\tlvx " #v ",11,1\n\t"
__asm__(
    ".text\n\t.globl p3fes360_vu1_again\n\t.type p3fes360_vu1_again,@function\n\t.align 4\n"
    "p3fes360_vu1_again:\n\t"
    "stwu 1,-432(1)\n\t" P3_GPRS(P3_SAVE) "mflr 0\n\tstw 0,104(1)\n\t" P3_VECS(P3_SAVE_V)
    "bl p3fes360_vu1_do_again\n\t"
    P3_VECS(P3_BACK_V) "lwz 0,104(1)\n\tmtlr 0\n\t" P3_GPRS(P3_BACK) "addi 1,1,432\n\tblr\n\t"
    ".long 0\n\t.size p3fes360_vu1_again,.-p3fes360_vu1_again\n");
#endif

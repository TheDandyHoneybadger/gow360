#pragma once

// The call just made may have lost every vector register, those a function must preserve among them.
#if defined(__ALTIVEC__)
#define P3FES360_VECTORS_LOST()                                                                                                \
    __asm__ volatile("" : : : "v14", "v15", "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", \
                     "v28", "v29", "v30", "v31", "r14", "r15", "r16", "r17", "r18", "r19", "r20", "r21", "r22", "r23", \
                     "r24", "r25", "r26", "r27", "r28", "r29", "r30")
#else
#define P3FES360_VECTORS_LOST() ((void)0)
#endif

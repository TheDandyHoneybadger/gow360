#pragma once

// The call just made may have lost every vector register, those a function must preserve among them.
#if defined(__ALTIVEC__)
#define P3FES360_VECTORS_LOST()                                                                                                \
    __asm__ volatile("" : : : "v14", "v15", "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", \
                     "v28", "v29", "v30", "v31")
#else
#define P3FES360_VECTORS_LOST() ((void)0)
#endif

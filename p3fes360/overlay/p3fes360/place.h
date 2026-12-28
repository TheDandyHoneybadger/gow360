// Where the graphics pipeline's worker threads run.
#pragma once
#ifdef __XSDK__
#include "xsdk/thread.h"
#endif

namespace p3fes360 {
inline void place_worker([[maybe_unused]] unsigned hardware_thread) {
#ifdef __XSDK__
    xsdk_thread_move(hardware_thread);
#endif
}
} // namespace p3fes360

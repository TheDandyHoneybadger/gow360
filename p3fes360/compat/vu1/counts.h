// What the compiled VU1 programs count for the log. Written by their thread, read by another: a number may be a moment old.
#pragma once
#include <cstdint>
namespace p3fes360 {
inline std::uint32_t g_vu1_undone = 0;   // fast blocks undone
inline std::uint32_t g_vu1_careful = 0;  // blocks sent to their careful version because of that
}

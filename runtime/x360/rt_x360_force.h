/* Force-included first in every file of the Xbox 360 project (ForcedIncludeFiles). The
 * runtime's Windows code paths (files, threads, fibers, timers) also fit the 360, so _WIN32 is
 * on; desktop-only code tests !_XBOX. */
#pragma once
#ifndef _WIN32
#define _WIN32 1
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

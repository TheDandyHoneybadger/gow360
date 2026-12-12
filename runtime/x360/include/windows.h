/* Xbox 360 stand-in for <windows.h>: the runtime's _WIN32 code paths use only APIs the 360
 * kernel also has (files, threads, events, fibers, QueryPerformanceCounter), all in <xtl.h>.
 * This folder is first on the include path of the Xbox 360 project only. */
#pragma once
#include <xtl.h>
#include <stdio.h>

#ifndef GetTickCount64
#define GetTickCount64() ((ULONGLONG)GetTickCount())
#endif

/* frame recording through ffmpeg (rt_frames.c, a debug option) has no pipe on the 360 */
FILE *_popen(const char *cmd, const char *mode);
int _pclose(FILE *f);

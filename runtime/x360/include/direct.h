/* Xbox 360 stand-in for <direct.h>: _mkdir via CreateDirectory (x360/rt_x360_main.c). */
#pragma once
int rt_x360_mkdir(const char *path);
#define _mkdir rt_x360_mkdir

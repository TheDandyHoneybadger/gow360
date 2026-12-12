/* Xbox 360 host paths. The runtime builds paths with "/" and relative to the current folder;
 * the 360 wants "\" and has no current folder. These wrappers turn "ms0/PSP/SAVEDATA/x" into
 * "game:\ms0\PSP\SAVEDATA\x". Included last, by the files that touch host files only. */
#pragma once
#include <stdio.h>
#include <xtl.h>

FILE *rt_x360_fopen(const char *path, const char *mode);
int rt_x360_remove(const char *path);
DWORD rt_x360_GetFileAttributesA(const char *path);
HANDLE rt_x360_FindFirstFileA(const char *pattern, WIN32_FIND_DATAA *fd);
BOOL rt_x360_CreateDirectoryA(const char *path, LPSECURITY_ATTRIBUTES sa);
int rt_x360_mkdir(const char *path);

#define fopen rt_x360_fopen
#define remove rt_x360_remove
#define GetFileAttributesA rt_x360_GetFileAttributesA
#define FindFirstFileA rt_x360_FindFirstFileA
#define CreateDirectoryA rt_x360_CreateDirectoryA

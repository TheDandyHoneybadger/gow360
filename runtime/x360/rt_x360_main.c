/* Xbox 360 entry point, host path translation and the stubs for what the console build leaves
 * out (H.264 movies, ffmpeg pipes). Compiled as C++ like the rest of the 360 build. */
#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../rt_h264dec.h"

int rt_main(int argc, char **argv);  /* rt_main.c's main(), renamed for the 360 */
extern const char *const RT_GAME_ID;

/* ---- paths ---------------------------------------------------------------------------- */

static void host_path(const char *in, char *out, size_t cap) {
    size_t n = 0;
    if (!strchr(in, ':')) {  /* relative: the folder default.xex runs from */
        const char *root = "game:\\";
        while (*root && n + 1 < cap) out[n++] = *root++;
    }
    for (; *in && n + 1 < cap; in++) {
        char ch = *in == '/' ? '\\' : *in;
        if (ch == '\\' && n && out[n - 1] == '\\') continue;  /* "a//b" */
        out[n++] = ch;
    }
    out[n] = 0;
}

FILE *rt_x360_fopen(const char *path, const char *mode) {
    char p[MAX_PATH];
    host_path(path, p, sizeof(p));
    return fopen(p, mode);
}

int rt_x360_remove(const char *path) {
    char p[MAX_PATH];
    host_path(path, p, sizeof(p));
    return DeleteFileA(p) ? 0 : -1;
}

DWORD rt_x360_GetFileAttributesA(const char *path) {
    char p[MAX_PATH];
    host_path(path, p, sizeof(p));
    size_t n = strlen(p);
    if (n > 1 && p[n - 1] == '\\' && p[n - 2] != ':') p[n - 1] = 0;
    return GetFileAttributesA(p);
}

HANDLE rt_x360_FindFirstFileA(const char *pattern, WIN32_FIND_DATAA *fd) {
    char p[MAX_PATH];
    host_path(pattern, p, sizeof(p));
    return FindFirstFileA(p, fd);
}

BOOL rt_x360_CreateDirectoryA(const char *path, LPSECURITY_ATTRIBUTES sa) {
    char p[MAX_PATH];
    host_path(path, p, sizeof(p));
    return CreateDirectoryA(p, sa);
}

int rt_x360_mkdir(const char *path) {
    char p[MAX_PATH];
    host_path(path, p, sizeof(p));
    return CreateDirectoryA(p, NULL) ? 0 : -1;
}

/* ---- left out on the console ------------------------------------------------------------ */

/* Movies (PSMF, H.264): OpenH264 is not built for the 360 yet; the launcher passes
 * --skip-movies, and a decoder that cannot open makes sceMpeg report no picture. */
RtH264Dec *rt_h264dec_open(void) { return NULL; }
void rt_h264dec_close(RtH264Dec *d) { (void)d; }
int rt_h264dec_decode(RtH264Dec *d, const uint8_t *au, int size, RtH264Pic *pic) { (void)d; (void)au; (void)size; (void)pic; return -1; }

FILE *_popen(const char *cmd, const char *mode) { (void)cmd; (void)mode; return NULL; }
int _pclose(FILE *f) { (void)f; return -1; }

/* ---- entry ------------------------------------------------------------------------------ */

static int exists(const char *p) { return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES; }

void __cdecl main() {
    /* stdout/stderr -> game:\gow_log.txt (a retail/RGH console has no debugger output) */
    freopen("game:\\gow_log.txt", "w", stdout);
    freopen("game:\\gow_log_err.txt", "w", stderr);
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    /* the disc: game:\<GAME ID>.iso (e.g. UCUS98653.iso), else game:\game.iso */
    static char iso[MAX_PATH];
    _snprintf(iso, sizeof(iso) - 1, "game:\\%s.iso", RT_GAME_ID);
    if (!exists(iso)) strcpy(iso, "game:\\game.iso");
    if (!exists(iso)) printf("[x360] no disc image: put the .iso next to default.xex as %s.iso or game.iso\n", RT_GAME_ID);

    if (!exists("game:\\image.bin")) printf("[x360] game:\\image.bin is missing (copy it from build\\gen\\<GAME>_full)\n");
    CreateDirectoryA("game:\\ms0", NULL);  /* memory stick: saves go to game:\ms0\PSP\SAVEDATA */

    char *argv[] = {
        (char *)"gow_rt", (char *)"--image", (char *)"game:\\image.bin", (char *)"--boot", (char *)"--disc", iso, (char *)"--ms0", (char *)"game:\\ms0",
        (char *)"--window", (char *)"--renderer", (char *)"soft", (char *)"--skip-movies",
    };
    int r = rt_main((int)(sizeof(argv) / sizeof(argv[0])), argv);
    printf("[x360] runtime exited with %d\n", r);
    fflush(stdout);
    XLaunchNewImage(XLAUNCH_KEYWORD_DEFAULT_APP, 0);
}

/* Xbox 360 (xsdk) entry point and the stubs for what the console build leaves out.
 * xsdk's start calls main() with only the .xex's name, and runs it in game:\ (the folder the
 * title was launched from), so the runtime's arguments are made here. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#include "psp_rt.h"
#include "rt_h264dec.h"

int rt_main(int argc, char **argv);  /* rt_main.c's main(), renamed for the console */

/* Movies (PSMF, H.264): OpenH264 isn't built for the console yet; --skip-movies is passed, and
 * a decoder that cannot open makes sceMpeg report no picture. */
RtH264Dec *rt_h264dec_open(void) { return NULL; }
void rt_h264dec_close(RtH264Dec *d) { (void)d; }
int rt_h264dec_decode(RtH264Dec *d, const uint8_t *au, int size, RtH264Pic *pic) {
    (void)d; (void)au; (void)size; (void)pic;
    return -1;
}

/* newlib's clock() asks times(), which xsdk doesn't provide: the title's run time, from the
 * monotonic clock, all of it counted as user time */
clock_t times(struct tms *t) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    clock_t c = (clock_t)((long long)ts.tv_sec * CLOCKS_PER_SEC + (long long)ts.tv_nsec / (1000000000LL / CLOCKS_PER_SEC));
    if (t) {
        t->tms_utime = c;
        t->tms_stime = 0;
        t->tms_cutime = 0;
        t->tms_cstime = 0;
    }
    return c;
}

static int exists(const char *p) { return access(p, F_OK) == 0; }

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    /* the disc: <GAME ID>.iso (e.g. UCUS98653.iso) beside the .xex, else game.iso */
    static char iso[64];
    snprintf(iso, sizeof(iso), "%s.iso", RT_GAME_ID);
    if (!exists(iso)) strcpy(iso, "game.iso");
    if (!exists(iso)) printf("[xenon] no disc image: put the .iso beside the .xex as %s.iso or game.iso\n", RT_GAME_ID);
    if (!exists("image.bin")) printf("[xenon] image.bin is missing (copy it from build/gen/<GAME>_full)\n");
    /* memory stick: saves in game:\ms0\PSP\SAVEDATA; Xenia's game: is read-only, its cache: isn't */
    static char ms0[32] = "ms0";
    if (mkdir(ms0, 0777) != 0 && !exists(ms0)) {
        strcpy(ms0, "cache:\\ms0");
        mkdir(ms0, 0777);
        printf("[xenon] game: is read-only (Xenia?): saves go to %s\n", ms0);
        extern int rt_fiber_threads;  /* rt_fiber.c: no stack switching under Xenia ("Overflowed stackpoints!") */
        rt_fiber_threads = 1;
    }
    char *args[] = {
        (char *)"gow360", (char *)"--image", (char *)"image.bin", (char *)"--boot", (char *)"--disc", iso,
        (char *)"--ms0", ms0, (char *)"--window", (char *)"--renderer", (char *)"gpu", (char *)"--skip-movies",
    };
    /* more arguments, for tests without a rebuild: gow360_args.txt beside the .xex, separated by
     * spaces or lines (e.g. "--mute" or "--perf-csv cache:\perf.csv") */
    char *all[64];
    int n = 0;
    for (size_t i = 0; i < sizeof(args) / sizeof(args[0]); i++) all[n++] = args[i];
    static char extra[2048];
    FILE *f = fopen("gow360_args.txt", "r");
    if (f) {
        size_t got = fread(extra, 1, sizeof(extra) - 1, f);
        fclose(f);
        extra[got] = 0;
        for (char *c = extra; *c; c++)  /* "# ..." to the end of the line is a comment */
            if (*c == '#') while (*c && *c != '\n') *c++ = ' ';
        for (char *t = strtok(extra, " \t\r\n"); t && n < 63; t = strtok(NULL, " \t\r\n")) {
            if (!strcmp(t, "--fiber-spin")) {  /* Xenia: spin before sleeping on a switch (rt_fiber.c) */
                char *v = strtok(NULL, " \t\r\n");
                if (v) { setenv("RT_FIBER_SPIN", v, 1); printf("[xenon] fiber spin %s\n", v); }
                continue;
            }
            if (!strcmp(t, "--ge-hwthread")) {  /* the Xenon hardware thread (0-5) the display lists run on (rt_ge.c) */
                char *v = strtok(NULL, " \t\r\n");
                if (v) { setenv("RT_GE_HWTHREAD", v, 1); printf("[xenon] GE on hardware thread %s\n", v); }
                continue;
            }
            /* the console's own switches, read here: --no-tl (transform on the CPU), --no-xf (one thread for it) */
            if (!strcmp(t, "--gpu-sync")) { setenv("RT_GPU_ASYNC", "0", 1); printf("[xenon] T&L draws on the GE's thread\n"); continue; }
            if (!strcmp(t, "--gpu-hwthread")) {  /* the hardware thread (0-5) of the renderer's thread (rt_gpu_xsdk.inc) */
                char *v = strtok(NULL, " \t\r\n");
                if (v) { setenv("RT_GPU_HWTHREAD", v, 1); printf("[xenon] renderer on hardware thread %s\n", v); }
                continue;
            }
            if (!strcmp(t, "--ge-sync")) { setenv("RT_GE_ASYNC", "0", 1); printf("[xenon] display lists on the game's thread\n"); continue; }
            if (!strcmp(t, "--no-tl")) { setenv("RT_TL", "0", 1); printf("[xenon] hardware T&L off\n"); continue; }
            if (!strcmp(t, "--no-xf")) { setenv("RT_XF_THREADS", "0", 1); printf("[xenon] vertex threads off\n"); continue; }
            if (!strcmp(t, "--no-tl-join")) { setenv("RT_TL_JOIN", "0", 1); printf("[xenon] T&L draws not joined\n"); continue; }
            if (!strcmp(t, "--gpu-no-rtt")) { setenv("RT_GPU_NO_RTT", "1", 1); printf("[xenon] targets as textures through memory\n"); continue; }
            if (!strcmp(t, "--gpu-dump")) {  /* --gpu-dump N: every GPU target saved as .bmp at frame N */
                char *v = strtok(NULL, " \t\r\n");
                if (v) { setenv("RT_GPU_DUMP", v, 1); printf("[xenon] GPU targets dumped at frame %s\n", v); }
                continue;
            }
            if (!strcmp(t, "--gpu-show-memory")) { setenv("RT_GPU_SHOW_MEM", "1", 1); printf("[xenon] GPU frames shown from memory\n"); continue; }
            if (!strcmp(t, "--no-tl-memo")) { setenv("RT_TL_MEMO", "0", 1); printf("[xenon] mesh hashes not kept by address\n"); continue; }
            if (!strcmp(t, "--prof-every")) {  /* --prof-every N: the draw path timed in one frame of N (rt_clock.h) */
                char *v = strtok(NULL, " \t\r\n");
                if (v) { setenv("RT_PROF_EVERY", v, 1); printf("[xenon] timings in one frame of %s\n", v); }
                continue;
            }
            if (!strcmp(t, "--no-tl-cache")) { setenv("RT_TL_CACHE", "0", 1); printf("[xenon] T&L vertex cache off\n"); continue; }
            all[n++] = t;
            printf("[xenon] extra argument: %s\n", t);
        }
    }
    all[n] = NULL;
    int r = rt_main(n, all);
    printf("[xenon] runtime exited with %d\n", r);
    fflush(stdout);
    return r;  /* back to the dashboard */
}

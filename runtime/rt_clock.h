/* Microseconds from a monotonic clock, cheap enough to time each draw with.
 * xsdk: the CPU's time base read straight (3 mftb), scaled with two 32x32 multiplies. clock_gettime there does the
 * same reads and then three 64-bit divisions, library calls in 32-bit code: the GE's profiling called it about 30 000
 * times a frame. Same clock and rate as xsdk's CLOCK_MONOTONIC (49.875 MHz, xsdk src/time.c), so the two agree. */
#ifndef RT_CLOCK_H
#define RT_CLOCK_H
#include <stdint.h>
#include <time.h>

static inline uint64_t rt_clock_us(void) {
#if defined(__XSDK__)
    uint32_t hi, lo, check;
    do {
        __asm__ volatile("mftbu %0" : "=r"(hi));
        __asm__ volatile("mftb %0" : "=r"(lo));
        __asm__ volatile("mftbu %0" : "=r"(check));
    } while (hi != check);
    /* ticks * 1e6 / 49 875 000 = ticks * M / 2^32, M = 2^32 * 1e6 / 49 875 000 */
    const uint64_t M = 86114633u;
    return (uint64_t)hi * M + (((uint64_t)lo * M) >> 32);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}

/* The draw path's timings (the per-frame logs): taken in one frame of rt_prof_every (8 on the Xbox 360, RT_PROF_EVERY),
 * the others untimed. A draw read the clock about 10 times, 100 000 reads a frame in play, each one a call out of the
 * emulator's code under Xenia. rt_prof_live flips between frames (rt_prof_next_frame, at the flip, on the thread that
 * draws), never inside a draw. Reports divide timings by the frames timed (rt_prof_frames). */
extern int rt_prof_live;
extern uint64_t rt_prof_frames;
void rt_prof_next_frame(void);
#if defined(__XSDK__)
#define RT_PROF_NOW() rt_clock_us()
#else
uint64_t rt_frames_host_us(void);
#define RT_PROF_NOW() rt_frames_host_us()
#endif
static inline uint64_t rt_prof_us(void) { return rt_prof_live ? RT_PROF_NOW() : 0; }
#define RT_PROF_ADD(acc, t0) do { uint64_t t0_ = (t0); if (t0_) (acc) += RT_PROF_NOW() - t0_; } while (0)
#endif

/* Xbox 360 audio through xsdk: included by rt_audio.c in place of the SDL3 stream when
 * __XSDK__ is defined.
 *
 * The mix (44100 Hz, stereo, int16) goes into a single-producer, single-consumer ring. A
 * feeder thread of its own, on hardware thread 5, waits in xsdk_audio_next_frame for each
 * 256-sample frame the kernel's render driver wants (6 channels of float at 48 kHz, a channel
 * after another), resamples into front left and right, and writes silence to the other four.
 * As the SDL path, the ring is held near 50 ms: the resampling step is nudged by up to 0.5%
 * by how full it is, and a ring found nearly empty is refilled with silence. */
#include <pthread.h>

#include "xsdk/audio.h"
#include "xsdk/kernel.h"
#include "xsdk/thread.h"

#define TARGET_FRAMES 2205u  /* 50 ms */
#define LOW_FRAMES 441u      /* 10 ms */
#define RING_FRAMES 16384u   /* 370 ms, a power of two */

static int16_t xa_ring[RING_FRAMES * 2];
static uint32_t xa_head, xa_tail;  /* frames written / read; the producer owns head, the feeder tail */
static double xa_pos;             /* the feeder's fractional position between tail and tail + 1 */
static double g_level = TARGET_FRAMES;
static volatile int g_paused, g_running;
static int g_open, g_primed;
static uint64_t g_underruns;
static double g_underrun_at[8];
static pthread_t g_feeder;

static uint32_t ring_fill(void) {
    return __atomic_load_n(&xa_head, __ATOMIC_ACQUIRE) - __atomic_load_n(&xa_tail, __ATOMIC_ACQUIRE);
}

static void *feeder(void *arg) {
    (void)arg;
    xsdk_thread_move(5);
    const double base = 44100.0 / XSDK_AUDIO_RATE_HZ;
    while (g_running) {
        float *frame;
        NTSTATUS st = xsdk_audio_next_frame(100, &frame);
        if (st == STATUS_IO_TIMEOUT) continue;
        if (!NT_SUCCESS(st)) break;  /* closed */
        float *l = frame + XSDK_AUDIO_FRONT_LEFT * XSDK_AUDIO_FRAME_SAMPLES;
        float *r = frame + XSDK_AUDIO_FRONT_RIGHT * XSDK_AUDIO_FRAME_SAMPLES;
        memset(frame, 0, sizeof(float) * XSDK_AUDIO_FRAME_FLOATS);
        if (!g_paused) {
            uint32_t tail = xa_tail, avail = __atomic_load_n(&xa_head, __ATOMIC_ACQUIRE) - tail;
            /* drift: a fuller ring plays a little faster, an emptier one a little slower */
            double step = base * (1.0 + 0.01 * ((double)avail - TARGET_FRAMES) / TARGET_FRAMES);
            if (step < base * 0.995) step = base * 0.995;
            if (step > base * 1.005) step = base * 1.005;
            double pos = xa_pos;
            for (int i = 0; i < XSDK_AUDIO_FRAME_SAMPLES; i++) {
                uint32_t k = (uint32_t)pos;
                if (k + 1 >= avail) break;  /* ran dry: the rest of the frame stays silent */
                float t = (float)(pos - k);
                const int16_t *a = &xa_ring[((tail + k) & (RING_FRAMES - 1)) * 2];
                const int16_t *b = &xa_ring[((tail + k + 1) & (RING_FRAMES - 1)) * 2];
                l[i] = (a[0] + (b[0] - a[0]) * t) * (1.0f / 32768.0f);
                r[i] = (a[1] + (b[1] - a[1]) * t) * (1.0f / 32768.0f);
                pos += step;
            }
            uint32_t used = (uint32_t)pos;
            if (used > avail) used = avail;
            xa_pos = pos - used;
            __atomic_store_n(&xa_tail, tail + used, __ATOMIC_RELEASE);
        }
        xsdk_audio_queue_frame();
    }
    return NULL;
}

static int sdl_open(void) {
    NTSTATUS st = xsdk_audio_open(0);  /* 8 frames (43 ms) queued in the driver */
    if (!NT_SUCCESS(st)) { fprintf(stderr, "[audio] xsdk_audio_open: 0x%08X\n", (unsigned)st); return 0; }
    g_open = 1;
    g_running = 1;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 64 * 1024);
    if (pthread_create(&g_feeder, &a, feeder, NULL) != 0) {
        fprintf(stderr, "[audio] no feeder thread\n");
        pthread_attr_destroy(&a);
        xsdk_audio_close();
        g_open = 0;
        return 0;
    }
    pthread_attr_destroy(&a);
    printf("[audio] xsdk, 44100 Hz stereo resampled to 48 kHz 5.1, %u ms ring target\n", TARGET_FRAMES * 1000 / 44100);
    return 1;
}

static void sdl_put(const int16_t *s, uint32_t frames) {
    if (!g_open) return;
    uint32_t head = xa_head;
    uint32_t space = RING_FRAMES - (head - __atomic_load_n(&xa_tail, __ATOMIC_ACQUIRE));
    if (frames > space) frames = space;  /* full: drop the rest, as a device would */
    for (uint32_t i = 0; i < frames; i++) {
        int16_t *d = &xa_ring[((head + i) & (RING_FRAMES - 1)) * 2];
        d[0] = s[i * 2];
        d[1] = s[i * 2 + 1];
    }
    __atomic_store_n(&xa_head, head + frames, __ATOMIC_RELEASE);
}

static void sdl_silence(uint32_t frames) {
    static const int16_t zero[512 * 2];
    while (frames) {
        uint32_t n = frames > 512 ? 512 : frames;
        sdl_put(zero, n);
        frames -= n;
    }
}

void rt_audio_host_sync(void) {
    if (!g_open) return;
    uint32_t queued = ring_fill();
    if (queued < LOW_FRAMES) {
        sdl_silence(TARGET_FRAMES - queued);
        if (g_primed && g_nonzero) {
            if (g_underruns < 8) g_underrun_at[g_underruns] = (double)g_flushed / 44100;
            g_underruns++;
        }
        g_primed = 1;
        g_level = TARGET_FRAMES;
        return;
    }
    g_primed = 1;
    g_level += (queued - g_level) * 0.02;
}

void rt_audio_pause(int on) { g_paused = on; }

static void sdl_close(void) {
    if (!g_open) return;
    g_running = 0;
    xsdk_audio_close();  /* wakes the feeder */
    pthread_join(g_feeder, NULL);
    XsdkAudioStats s;
    xsdk_audio_stats(&s);
    printf("[audio] %u frames played, %u silent (driver), %llu ring underruns\n", (unsigned)s.played, (unsigned)s.silent,
           (unsigned long long)g_underruns);
    g_open = 0;
}

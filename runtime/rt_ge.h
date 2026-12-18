/* PSP GE (graphics engine): display-list interpreter and software renderer. */
#pragma once
#include <stdint.h>

/* Executes a display list synchronously (lists are processed when enqueued).
 * stall = 0 means "run to the end of the list". */
void rt_ge_run(uint32_t list, uint32_t stall);
void rt_ge_report(void);
/* which renderers draw: software (into PSP memory), GPU (rt_gpu.c), or both */
void rt_ge_set_renderer(int soft, int gpu);
/* --fast-forward: primitives are skipped (lists, state, palettes and transfers still run),
 * which leaves the game's own state as it would be; set per frame in sceDisplaySetFrameBuf */
extern int rt_ge_skip_draw;
/* PSP memory may have changed (e.g. a new frame): GPU texture contents are re-checked */
void ge_memory_changed(void);
/* The CPU side (e.g. the video decoder) wrote w x h pixels of bpp bytes at addr, rows pitch bytes apart */
void rt_ge_cpu_wrote(uint32_t addr, uint32_t pitch, int w, int h, int bpp);

/* The GE on its own hardware thread, as the PSP's runs beside its CPU (xsdk builds; RT_GE_ASYNC=0 or --ge-sync turns
 * it off; elsewhere everything below runs at once, on the caller's thread). One queue, in order: display lists
 * (sceGeListEnQueue) and frame flips (sceDisplaySetFrameBuf), so the game's code for the next frame runs while the
 * last one draws and goes to the screen. A list with a stall address runs at once, after the queue. */
void rt_ge_submit_list(uint32_t id, uint32_t list, uint32_t stall);
/* the flip: present(frame, now, addr, stride, format) runs after the lists before it; at most one flip waits */
typedef int (*RtGePresentFn)(uint64_t frame, uint64_t now_us, uint32_t addr, uint32_t stride, uint32_t format);
void rt_ge_submit_present(RtGePresentFn present, uint64_t frame, uint64_t now_us, uint32_t addr, uint32_t stride,
                          uint32_t format);
int rt_ge_list_done(uint32_t id);      /* list id has run */
void rt_ge_wait_list(uint32_t id);     /* until it has */
void rt_ge_wait_idle(void);            /* until the queue is empty */
int rt_ge_closed(void);                /* a flip reported the window closed */
extern uint64_t rt_ge_wait_us;         /* the game's thread waiting for the GE's, all along */
extern int rt_ge_async;                /* the GE runs on its own thread */

/* Writes the 480x272 image shown by sceDisplaySetFrameBuf to a PNG file. */

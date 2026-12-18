/* Xbox 360 host through xsdk (homebrew SDK, no Microsoft code): included by rt_host.c in place of
 * the SDL3 window when __XSDK__ is defined.
 *
 * Video: the software renderer's PSP framebuffer (480x272) is converted to A8R8G8B8 on the CPU,
 * uploaded to a linear texture and drawn as one quad (blit.vert/blit.frag, compiled to Xenos
 * microcode at build time) into eDRAM, then resolved into the front buffer xsdk_present_begin
 * gives: 1280x720, 3 buffers, paced to vblank. Two textures alternate, each guarded by a GPU
 * fence, so the CPU never writes one a queued draw still reads.
 * Pacing: as the SDL window (virtual time held to the wall clock).
 * Input: XamInputGetState, PSP layout (A = cross, B = circle, X = square, Y = triangle, LB/LT = L,
 * RB/RT = R, Start, Back = select, D-pad, left stick = analog, right stick = evade). Hold
 * Back + Start + LB + RB for two seconds to quit. A movie is skipped with Start or A. */

#include <time.h>

#include "gow360_shaders.h"  /* xsdk_add_shaders: blit_vert, blit_frag */
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

#define XS_BUFFERS 3
#define XS_BEGIN_TIMEOUT_MS 2000
#define XS_FENCE_TIMEOUT_MS 2000

static XsdkShader g_vs, g_ps;
static XsdkTexture g_tex[2];
static uint32_t g_tex_fence[2];
static int g_tex_ix;
static XsdkSamplerState g_samp_linear, g_samp_point;
static volatile uint32_t *g_quad;
static uint32_t *g_stage;  /* the converted frame, CPU memory */
static uint32_t g_w, g_h;
static int g_gpu_open, g_present_open;
static int g_win;
static int g_quit;
static int g_anchored;
static uint64_t g_wall0, g_virt0;
static uint64_t g_skips_made, g_skips_capped, g_skipped_us;
static uint64_t g_last_frame, g_title_t, g_title_frame;
static uint32_t g_eat;
static int g_movie_on, g_skip_req;
static uint32_t g_prev_pad;
static uint64_t g_quit_combo_since;
static uint64_t g_rumble_end;
static int g_rumbling;

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* nanosleep is about a millisecond late on the console: sleep most of it, spin the rest */
static void precise_sleep_us(uint64_t us) {
    uint64_t end = now_us() + us;
    if (us > 2500) {
        struct timespec ts = { 0, (long)(us - 2000) * 1000L };
        nanosleep(&ts, NULL);
    }
    while (now_us() < end) {
    }
}

/* volatile 32-bit stores into GPU memory (docs/PITFALLS.md), then the GPU's caches dropped */
static void write_gpu(volatile uint32_t *dst, const void *src, uint32_t bytes) {
    for (uint32_t i = 0; i < bytes / 4; i++) {
        uint32_t w;
        memcpy(&w, (const uint8_t *)src + i * 4, 4);
        dst[i] = w;
    }
    xsdk_gpu_invalidate(xsdk_gpu_address((void *)dst), bytes);
}

static int make_gpu_objects(void) {
    NTSTATUS st = xsdk_shader_load(&g_vs, blit_vert.container, blit_vert.container_bytes);
    if (NT_SUCCESS(st)) st = xsdk_shader_load(&g_ps, blit_frag.container, blit_frag.container_bytes);
    static const XsdkVertexElement layout[] = {
        { .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
        { .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8 },
    };
    static const uint32_t stride[1] = { 16 };
    if (NT_SUCCESS(st)) st = xsdk_shader_set_vertex_layout(&g_vs, layout, 2, stride);
    if (!NT_SUCCESS(st)) { fprintf(stderr, "[host] shaders: 0x%08X\n", (unsigned)st); return 0; }
    for (int i = 0; i < 2; i++) {
        st = xsdk_texture_create(&g_tex[i], XSDK_FORMAT_A8R8G8B8, DISP_W, DISP_H, 1, false);
        if (!NT_SUCCESS(st)) { fprintf(stderr, "[host] texture: 0x%08X\n", (unsigned)st); return 0; }
    }
    XsdkSampler s;
    memset(&s, 0, sizeof(s));
    s.address_u = s.address_v = s.address_w = XSDK_ADDRESS_CLAMP;
    s.mip_filter = XSDK_FILTER_POINT;
    s.mag_filter = s.min_filter = XSDK_FILTER_LINEAR;
    xsdk_texture_sampler_state(&g_samp_linear, &s);
    s.mag_filter = s.min_filter = XSDK_FILTER_POINT;
    xsdk_texture_sampler_state(&g_samp_point, &s);
    g_quad = (volatile uint32_t *)xsdk_gpu_alloc(64 * 1024);
    if (!g_quad) { fprintf(stderr, "[host] no GPU memory for the quad\n"); return 0; }
    g_stage = (uint32_t *)malloc((size_t)DISP_W * DISP_H * 4);
    return g_stage != NULL;
}

/* The quad, letterboxed: 480:272 (1.765) is a hair narrower than 16:9. Clip space is y up and
 * v = 0 the texture's first row (docs/GUIDE.md), so the top corners take v = 0. */
static void write_quad_uv(volatile uint32_t *dst, float u0, float v0, float u1, float v1) {
    float sx = (DISP_W / (float)DISP_H) / ((float)g_w / (float)g_h), sy = 1.0f;
    if (sx > 1.0f) { sy = 1.0f / sx; sx = 1.0f; }
    const float v[16] = { -sx, sy, u0, v0,   sx, sy, u1, v0,   -sx, -sy, u0, v1,   sx, -sy, u1, v1 };
    write_gpu(dst, v, sizeof(v));
}
static void write_quad(void) { write_quad_uv(g_quad, 0, 0, 1, 1); }

/* The Xenos renderer's frame (rt_gpu_xsdk.inc): its quad, one of two at 64 and 128 bytes, each kept till the GPU
 * has drawn with it */
const XsdkTexture *rt_gpu_xsdk_shown(float uv[4]);
static uint32_t g_gq_fence[2];
static float g_gq_uv[2][4];
static int g_gq_ix;

int rt_host_init(const HostOptions *o) {
    g_o = *o;
    if (g_o.input && !load_script(g_o.input)) return 0;
    setup_refresh();
    if (g_o.record_input && !rec_open(g_o.record_input)) return 0;
    if (!g_o.window) return 1;  /* headless (benchmarks, replays) */
    NTSTATUS st = xsdk_gpu_open();
    if (!NT_SUCCESS(st)) { fprintf(stderr, "[host] xsdk_gpu_open: 0x%08X\n", (unsigned)st); return 0; }
    g_gpu_open = 1;
    if (!make_gpu_objects()) return 0;
    st = xsdk_present_open(XSDK_DISPLAY_720P, XS_BUFFERS, 1, &g_w, &g_h);
    if (!NT_SUCCESS(st)) { fprintf(stderr, "[host] xsdk_present_open: 0x%08X\n", (unsigned)st); return 0; }
    g_present_open = 1;
    write_quad();
    g_win = 1;
    g_title_t = now_us();
    /* the Xenos renderer (rt_gpu_xsdk.inc), else the software one */
    if (g_o.gpu && !rt_gpu_init(NULL, NULL)) {
        printf("[host] the Xenos renderer could not start: the software renderer draws instead\n");
        g_o.gpu = 0;
        rt_ge_set_renderer(1, 0);
    }
    printf("[host] Xbox 360 (xsdk): %ux%u, %s renderer; Back+Start+LB+RB (hold) quits\n", (unsigned)g_w, (unsigned)g_h,
           rt_gpu_active() ? "Xenos GPU" : "software");
    return 1;
}

void rt_host_shutdown(void) {
    rt_host_record_close();
    rt_gpu_shutdown();
    if (g_skips_made)
        printf("[host] %llu virtual-time skips: %.1f ms in all; %llu shortened\n", (unsigned long long)g_skips_made,
               g_skipped_us / 1000.0, (unsigned long long)g_skips_capped);
    rt_host_rumble(0, 0);
    if (g_present_open) xsdk_present_close();
    if (g_gpu_open) {
        for (int i = 0; i < 2; i++) xsdk_texture_free(&g_tex[i]);
        if (g_quad) xsdk_gpu_free((void *)g_quad);
        xsdk_shader_free(&g_ps);
        xsdk_shader_free(&g_vs);
        xsdk_gpu_close();
    }
    free(g_stage);
    g_present_open = g_gpu_open = g_win = 0;
}

/* PSP framebuffer -> A8R8G8B8 words (0xAARRGGBB, the CPU's order, as xsdk_texture_upload takes) */
static void convert(uint32_t addr, uint32_t stride, uint32_t format) {
    for (int y = 0; y < DISP_H; y++) {
        uint32_t *o = g_stage + (size_t)y * DISP_W;
        if (format == 3) {
            const uint8_t *p = rt_ptr(addr + (uint32_t)y * stride * 4);  /* R, G, B, A in memory */
            for (int x = 0; x < DISP_W; x++, p += 4) o[x] = 0xFF000000u | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
            continue;
        }
        const uint8_t *p = rt_ptr(addr + (uint32_t)y * stride * 2);
        for (int x = 0; x < DISP_W; x++, p += 2) {
            uint32_t v = p[0] | (p[1] << 8), r, g, b;
            if (format == 0) { r = v & 31; g = (v >> 5) & 63; b = (v >> 11) & 31; r = (r << 3) | (r >> 2); g = (g << 2) | (g >> 4); b = (b << 3) | (b >> 2); }
            else if (format == 1) { r = v & 31; g = (v >> 5) & 31; b = (v >> 10) & 31; r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2); }
            else { r = (v & 15) * 17; g = ((v >> 4) & 15) * 17; b = ((v >> 8) & 15) * 17; }
            o[x] = 0xFF000000u | r << 16 | g << 8 | b;
        }
    }
}

static void poll_system(void);

static uint64_t g_present_us;  /* time in rt_host_present, all along */
static int host_present(uint64_t frame, uint32_t addr, uint32_t stride, uint32_t format);

int rt_host_present(uint64_t frame, uint32_t addr, uint32_t stride, uint32_t format) {
    uint64_t p0 = now_us();
    int r = host_present(frame, addr, stride, format);
    g_present_us += now_us() - p0;
    return r;
}

static int host_present(uint64_t frame, uint32_t addr, uint32_t stride, uint32_t format) {
    g_last_frame = frame;
    const XsdkTexture *gtex = NULL;
    float guv[4];
    if (rt_gpu_active()) {
        rt_gpu_present(addr, stride, format);
        gtex = rt_gpu_xsdk_shown(guv);  /* the frame straight from the GPU, else from memory */
    }
    if (!g_win) return 0;
    int k = g_tex_ix;
    uint32_t quad = 0;
    if (gtex) {
        int q = g_gq_ix;
        if (memcmp(g_gq_uv[q], guv, sizeof(guv))) {
            q = g_gq_ix ^= 1;
            if (g_gq_fence[q]) xsdk_gpu_wait(g_gq_fence[q], XS_FENCE_TIMEOUT_MS);
            write_quad_uv(g_quad + 16 * (1 + q), guv[0], guv[1], guv[2], guv[3]);
            memcpy(g_gq_uv[q], guv, sizeof(guv));
        }
        quad = 64u * (uint32_t)(1 + q);
    } else if (addr && stride) {
        k = g_tex_ix ^= 1;
        convert(addr, stride, format);
        if (g_tex_fence[k]) xsdk_gpu_wait(g_tex_fence[k], XS_FENCE_TIMEOUT_MS);  /* no queued draw reads it */
        xsdk_texture_upload(&g_tex[k], 0, g_stage, DISP_W * 4);
        xsdk_gpu_invalidate(g_tex[k].address, g_tex[k].size_bytes);
    }
    uint32_t fb;
    NTSTATUS st = xsdk_present_begin(&fb, XS_BEGIN_TIMEOUT_MS);
    if (!NT_SUCCESS(st)) {
        fprintf(stderr, "[host] xsdk_present_begin: 0x%08X (GPU hung?)\n", (unsigned)st);
        g_quit = 1;
        return g_quit;
    }
    /* a resolve leaves no target, shaders or texture slot 0 behind: all set again each frame */
    /* colour and (unused) depth on the same tiles, 0 to 719: the Xenos renderer's targets sit above */
    xsdk_gpu_set_target_at(g_w, g_h, 0, 0);
    xsdk_gpu_set_shaders(&g_vs, &g_ps);
    xsdk_built_shader_set_literals(&blit_vert);
    xsdk_built_shader_set_literals(&blit_frag);
    xsdk_gpu_set_texture(BLIT_FRAG_SAMPLER_0_0, gtex ? gtex : &g_tex[k], g_o.nearest ? &g_samp_point : &g_samp_linear);
    xsdk_gpu_set_vertices(0, xsdk_gpu_address((void *)g_quad) + quad, 64);
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
    if (rt_gpu_active()) xsdk_gpu_set_resolve_clears(true, false);  /* the renderer keeps its targets uncleared */
    xsdk_gpu_resolve(fb, g_w, g_h, 0xFF000000u);
    if (rt_gpu_active()) xsdk_gpu_set_resolve_clears(false, false);
    g_tex_fence[k] = xsdk_gpu_fence();
    if (gtex) g_gq_fence[g_gq_ix] = g_tex_fence[k];
    xsdk_present_end();
    poll_system();
    uint64_t t = now_us();
    if (t - g_title_t >= 5000000) {
        printf("[host] %.1f fps (frame %llu)\n", (frame - g_title_frame) * 1e6 / (double)(t - g_title_t), (unsigned long long)frame);
        {
            extern uint64_t rt_ge_total_us;  /* rt_ge.c: display lists, the renderer's work inside */
            extern uint64_t rt_ge_wait_us;
            extern int rt_ge_async;
            static uint64_t ge0, pr0;
            double fr = (double)(frame - g_title_frame ? frame - g_title_frame : 1);
            static uint64_t gw0;
            if (rt_ge_async)  /* the GE's thread: lists + present; the game's: everything else, and its waits for the GE */
                printf("[host] ms per frame: GE thread %.2f display lists + %.2f present; game thread waits %.2f for the GE "
                       "(the frame is the longer of the two threads)\n", (rt_ge_total_us - ge0) / 1000.0 / fr,
                       (g_present_us - pr0) / 1000.0 / fr, (rt_ge_wait_us - gw0) / 1000.0 / fr);
            else
                printf("[host] ms per frame: %.2f display lists (geometry on the CPU + renderer), %.2f present, %.2f the rest "
                       "(game code, waits)\n", (rt_ge_total_us - ge0) / 1000.0 / fr, (g_present_us - pr0) / 1000.0 / fr,
                       (t - g_title_t) / 1000.0 / fr - (rt_ge_total_us - ge0) / 1000.0 / fr - (g_present_us - pr0) / 1000.0 / fr);
            gw0 = rt_ge_wait_us;
            extern uint64_t rt_fiber_switches;  /* rt_fiber.c: PSP threads and the game's script coroutines */
            static uint64_t sw0;
            printf("[host] fiber switches per frame: %.0f\n", (rt_fiber_switches - sw0) / fr);
            sw0 = rt_fiber_switches;
            ge0 = rt_ge_total_us;
            pr0 = g_present_us;
        }
        {
            extern void rt_ge_profile_report(double frames);  /* rt_gesoft.c */
            rt_ge_profile_report((double)(frame - g_title_frame));
        }
        if (rt_gpu_active()) rt_gpu_report();  /* counters so far: write-backs, loads, CPU writes, ... */
        g_title_t = t;
        g_title_frame = frame;
    }
    return g_quit;
}

#define SKIP_MIN_US 4000
#define SKIP_MAX_US 100000
#define SKIP_HEADROOM_US 10000

static void rec_skip(uint64_t now, uint64_t next, uint64_t us) {
    if (!g_rec) return;
    fprintf(g_rec, "skip=%llu:%llu:%llu\n", (unsigned long long)now, (unsigned long long)next, (unsigned long long)us);
}

int rt_host_idle(uint64_t now_virt, uint64_t next_virt) {
    if (!g_win) { replay_skips(now_virt, next_virt); return 0; }
    rt_audio_advance(next_virt);
    uint64_t wall = now_us();
    if (!g_anchored) { g_wall0 = wall; g_virt0 = now_virt; g_anchored = 1; }
    int64_t ahead = (int64_t)(g_wall0 + (next_virt - g_virt0)) - (int64_t)wall;
    if (ahead > 0) {
        while (ahead > 0 && !g_quit) {
            uint64_t slice = ahead > 8000 ? 8000 : (uint64_t)ahead;
            precise_sleep_us(slice);
            poll_system();
            ahead = (int64_t)(g_wall0 + (next_virt - g_virt0)) - (int64_t)now_us();
        }
    } else if (rt_display_hz() > 61 && next_virt > now_virt && -ahead >= SKIP_MIN_US && -ahead <= SKIP_MAX_US) {
        uint64_t want = (uint64_t)-ahead, budget = rt_audio_skip_budget_us(next_virt);
        budget = budget > SKIP_HEADROOM_US ? budget - SKIP_HEADROOM_US : 0;
        uint64_t sk = want < budget ? want : budget;
        if (sk < want) g_skips_capped++;
        if (sk >= SKIP_MIN_US) {
            k_idle_skip = sk;
            rec_skip(now_virt, next_virt, k_idle_skip);
            g_skips_made++;
            g_skipped_us += k_idle_skip;
        }
    } else if (ahead < -100000) {
        g_wall0 = wall;  /* more than 100 ms behind: run on from here */
        g_virt0 = next_virt;
    }
    rt_audio_host_sync();
    return g_quit;
}

static void set_motors(uint16_t speed) {
    INPUT_VIBRATION vib = { speed, speed };
    for (uint32_t i = 0; i < 4; i++) XamInputSetState(i, 0, &vib);
}

/* rumble timeout and the quit combo, every frame and while idling */
static void poll_system(void) {
    uint64_t t = now_us();
    if (g_rumbling && t >= g_rumble_end) { set_motors(0); g_rumbling = 0; }
    INPUT_STATE st;
    memset(&st, 0, sizeof(st));
    if (XamInputGetState(0, 0, &st) != ERROR_SUCCESS) { g_quit_combo_since = 0; return; }
    const uint16_t combo = INPUT_GAMEPAD_BACK | INPUT_GAMEPAD_START | INPUT_GAMEPAD_LEFT_SHOULDER | INPUT_GAMEPAD_RIGHT_SHOULDER;
    if ((st.gamepad.buttons & combo) == combo) {
        if (!g_quit_combo_since) g_quit_combo_since = t;
        else if (t - g_quit_combo_since > 2000000) g_quit = 1;
    } else {
        g_quit_combo_since = 0;
    }
}

void rt_host_rumble(float strength, int ms) {
    if (strength < 0) strength = 0;
    if (strength > 1) strength = 1;
    set_motors((uint16_t)(strength * 65535.0f));
    g_rumbling = strength > 0 && ms > 0;
    g_rumble_end = now_us() + (uint64_t)(ms > 0 ? ms : 0) * 1000u;
}

void rt_host_movie_playing(int on) {
    if (on != g_movie_on) g_skip_req = 0;
    g_movie_on = on;
}

int rt_host_take_movie_skip(void) {
    if (replay_movie_skip()) return 1;
    int r = g_skip_req || g_o.skip_movies;
    g_skip_req = 0;
    if (r && g_rec) fprintf(g_rec, "movie=%llu\n", (unsigned long long)k_now);
    return r;
}

static int stick8(int16_t v) { return ((int)v + 32768) >> 8; }

static int live_input(uint32_t *out_b, int *lx, int *ly, uint64_t now_virt_us) {
    (void)now_virt_us;
    if (!g_win) return 0;
    uint32_t b = 0, pad_now = 0;
    int ax = 128, ay = 128;
    for (uint32_t i = 0; i < 4; i++) {
        INPUT_STATE st;
        memset(&st, 0, sizeof(st));
        if (XamInputGetState(i, 0, &st) != ERROR_SUCCESS) continue;
        const INPUT_GAMEPAD *g = &st.gamepad;
        uint32_t w = g->buttons;
        pad_now |= w;
        if (w & INPUT_GAMEPAD_A) b |= PSP_CROSS;
        if (w & INPUT_GAMEPAD_B) b |= PSP_CIRCLE;
        if (w & INPUT_GAMEPAD_X) b |= PSP_SQUARE;
        if (w & INPUT_GAMEPAD_Y) b |= PSP_TRIANGLE;
        if (w & INPUT_GAMEPAD_START) b |= PSP_START;
        if (w & INPUT_GAMEPAD_BACK) b |= PSP_SELECT;
        if (w & INPUT_GAMEPAD_DPAD_UP) b |= PSP_UP;
        if (w & INPUT_GAMEPAD_DPAD_DOWN) b |= PSP_DOWN;
        if (w & INPUT_GAMEPAD_DPAD_LEFT) b |= PSP_LEFT;
        if (w & INPUT_GAMEPAD_DPAD_RIGHT) b |= PSP_RIGHT;
        if ((w & INPUT_GAMEPAD_LEFT_SHOULDER) || g->left_trigger > 64) b |= PSP_LTRIGGER;
        if ((w & INPUT_GAMEPAD_RIGHT_SHOULDER) || g->right_trigger > 64) b |= PSP_RTRIGGER;
        if (abs(g->thumb_lx) > 7849 || abs(g->thumb_ly) > 7849) { ax = stick8(g->thumb_lx); ay = 255 - stick8(g->thumb_ly); }
        if (!g_o.no_stick_evade) {
            int rx = g->thumb_rx, ry = g->thumb_ry;
            if ((long long)rx * rx + (long long)ry * ry > 16000LL * 16000) {
                b |= PSP_LTRIGGER | PSP_RTRIGGER;
                ax = stick8(g->thumb_rx);
                ay = 255 - stick8(g->thumb_ry);
            }
        }
    }
    uint32_t pressed = pad_now & ~g_prev_pad;
    g_prev_pad = pad_now;
    if (g_movie_on && (pressed & (INPUT_GAMEPAD_START | INPUT_GAMEPAD_A))) {
        g_skip_req = 1;
        g_eat |= b & (PSP_START | PSP_CROSS);  /* the press skips the movie; the game doesn't see it */
    }
    g_eat &= b;
    b &= ~g_eat;
    *out_b = b;
    *lx = ax;
    *ly = ay;
    return 1;
}

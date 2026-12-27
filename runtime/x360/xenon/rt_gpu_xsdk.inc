/* Hardware renderer on the Xbox 360's Xenos, through xsdk: included by rt_gpu.c in place of the SDL3 GPU
 * renderer when __XSDK__ is defined.
 *
 * rt_gesoft.c decodes, transforms, lights, clips and assembles the primitives exactly as for the software
 * renderer and hands finished triangles (PSP screen space) to rt_gpu_draw, as on the PC; here Xenos rasterises,
 * textures, blends and tests them (x360/xenon/ge.vert, ge.frag).
 *
 * Write-back design. Each PSP framebuffer the game draws to is a render target in eDRAM (colour 8_8_8_8 and
 * depth/stencil D24S8), in one of a few fixed slots. What the GPU drew is written back into PSP memory, in the
 * framebuffer's own format, whenever something else needs it: the display (rt_gpu_present), a texture read from
 * there (rt_gpu_texture_is_target), a block transfer, a direct read (rt_gpu_sync_span). So the rest of the runtime
 * reads PSP memory as with the software renderer, and render-to-texture needs no snapshots: a texture from a
 * framebuffer is decoded from memory like any other. A target taking eDRAM starts from what memory holds (unless
 * its first draw clears all of it), and memory written by others (transfers, video) is drawn back in.
 *
 * Draws with the same state that follow each other (the PSP draws in many short strips) go out as one.
 *
 * - Render to texture: a texture inside a target is sampled from the target's resolved copy, on the GPU.
 * - The stencil, which the PSP keeps in the framebuffer's alpha, goes back there on write-back (a depth-stencil resolve)
 *   and comes from there when a target is loaded (stencil.frag, a bit a pass).
 * - Logic ops are blend factors: exact for CLEAR, SET, NOOP, INVERT, COPY_INVERTED; for AND, AND_REVERSE,
 *   AND_INVERTED, OR, XOR, NOR, EQUIV exact where colours are 0 or 255 (masks); OR_REVERSE, OR_INVERTED, NAND draw as
 *   COPY.
 * - What the CPU writes straight into a framebuffer is found by comparing memory with a copy kept of it (the shadow)
 *   at each frame's first draw there and at present, and drawn into eDRAM over what the GPU had.
 * Not done: two different fixed blend colours (the source one is applied in the pixel shader, as on the PC). */
#include <time.h>
#include "rt_clock.h"
#include <pthread.h>
#include "xsdk/thread.h"

#include "gow360_shaders.h"  /* xsdk_add_shaders: ge_vert, ge_frag, blit_vert, blit_frag */
#include "xsdk/gpu.h"
#include "xsdk/log.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

#define XG_SLOTS 16                 /* targets known; as many as fit are in eDRAM, the rest parked in GPU memory */
#define XG_STAGES 8                 /* staging textures for loads from memory, used in turn */
#define XG_RING_BYTES (16u << 20)   /* vertices, in two halves guarded by fences */
#define XG_VTX_FLOATS 16
#define XG_STAGE_W 512
#define XG_STAGE_H 512
#define XG_TEX_SLOTS 4096
#define XG_WAIT_MS 2000

typedef struct {
    int used;                 /* a PSP framebuffer is assigned */
    uint32_t addr, pitch;     /* pitch in bytes */
    int bpp, fmt, w, h;       /* w: the stride in pixels; h: rows the target holds */
    int uh, uw;               /* rows and columns drawn so far: past them memory is the game's (the PSP keeps
                               * textures beside and below small buffers, in the same rows) */
    int resident;             /* in eDRAM, at tile (colour) and tile + tiles (depth and stencil) */
    int tile, tiles;
    int parked;               /* out of eDRAM, its colour in rtex and depth in dtex: drawn back by restore.frag */
    int dirty, dx0, dy0, dx1, dy1;  /* eDRAM is newer than memory in [dx0, dx1) x [dy0, dy1) */
    uint64_t last;            /* frame last drawn */
    XsdkTexture rtex;         /* what resolves go into: read back, shown, sampled as a texture */
    int rtex_ok;
    uint32_t gen, rgen;       /* batches drawn; how many rtex has */
    int stencil_used;         /* a draw since the last write-back wrote the stencil */
    XsdkTexture dtex;         /* depth-stencil resolves, for the stencil */
    int dtex_ok;
    uint8_t *shadow;          /* memory as last loaded from or written back to: h * pitch bytes */
    uint64_t checked;         /* frame of the last comparison of memory with the shadow */
    int npend;                /* rectangles where memory changed under it (transfers), not loaded into eDRAM yet */
    int16_t pend[32][4];      /* x0, y0, x1, y1: loaded before anything draws to it, samples it or reads it back */
} XgTarget;
#define XG_PEND 32

typedef struct {
    uint64_t key;
    XsdkTexture tex;
    uint64_t used;
    int levels;
} XgTex;

typedef struct { uint32_t key; XsdkSamplerState s; } XgSampler;

static int xg_active;
static XgTarget xg_t[XG_SLOTS];
static int xg_cur = -1;       /* target set on the GPU, or -1 */
static uint32_t xg_tile0;     /* first eDRAM tile of ours: the display's 1280x720 target sits below (rt_host_xsdk.inc) */
static uint64_t xg_frame;
static XsdkShader xg_ge_vs, xg_ge_ps, xg_blit_vs, xg_blit_ps, xg_sten_ps, xg_rest_ps, xg_tl_vs;
static int xg_tl_ok;                   /* ge_tl.vert loaded: hardware transform and lighting */
static XsdkRasterState xg_raster[3];   /* culling none; dropping clockwise; dropping counter-clockwise */
/* the batch is one hardware-T&L draw (rt_gpu_draw_tl): its constants, vertices and indices in the ring */
static int xg_btl;
static GpuTL xg_tl;
static uint32_t xg_tl_ib, xg_tl_nidx, xg_tl_icap;   /* the batch's 32-bit indices, in the ring */
static float xg_pal[GPU_TL_SLOTS * 24 * 4];         /* the batch's bone palette */
static uint32_t xg_pal_used;
/* GPU memory the decoded vertices stay in (rt_gpu_tl_alloc), indexed from its start */
#define XG_ARENA_BYTES (64u << 20)
static uint8_t *xg_arena;
static uint32_t xg_arena_addr, xg_arena_used;
static uint32_t xg_arena_dlo = ~0u, xg_arena_dhi;  /* written since the last draw: the GPU's caches told at the next */
/* The state the last batch set, kept while nothing else touched the GPU's state (xg_sv): a batch the same as the
 * last sets nothing again, and a T&L draw sends only the vertex constants that changed (xg_vc, while xg_vc_ok). */
typedef struct {
    GpuDraw d;
    void *tex;
    int tl, cull, src, sref, target, ox, oy;
    float xf[4];
} XgSig;
static XgSig xg_sig;
static int xg_sv, xg_vc_ok;
static float xg_vc[GE_TL_VERT_UNIFORM_0_0_REGISTERS * 4];
static volatile uint32_t *xg_ring;
static uint32_t xg_ring_addr, xg_ring_pos, xg_half_fence[2];
static XsdkTexture xg_stages[XG_STAGES], xg_white;
static uint32_t xg_stage_fence[XG_STAGES];
static int xg_stage_ix;
static int xg_atlas_x, xg_atlas_y, xg_atlas_rowh;  /* loads packed into the staging texture in shelves */
static uint32_t *xg_cpu;      /* CPU scratch: XG_STAGE_W x XG_STAGE_H words */
static XgTex *xg_tex;
static int xg_ntex;
static XgSampler xg_samp[128];
static int xg_nsamp;
static XsdkSamplerState xg_point;
static struct {
    uint64_t draws, batches, verts, writebacks, loads, tex_uploads, target_switches, rtt, cpu_writes, logic;
    uint64_t parks, restores, load_new, load_fmt, load_reload, load_px, new_targets, stage_waits, gpu_copies, tx_targets;
    uint64_t us_load, us_wb, us_wait, us_draw, us_frame0;
    uint64_t wb_tx, wb_tex, wb_sync, wb_reload, wb_cpu, wb_target;  /* what asked for each write-back */
    uint64_t tl_draws, tl_verts, tl_tris, state_sets, state_kept, vc_regs, tl_batches;
    uint64_t pend_dropped;    /* memory-change loads inside one already waiting: never drawn */
} xg_st;

/* the batch being gathered */
static GpuDraw xg_bd;
static int xg_bt = -1, xg_box, xg_boy, xg_bsref;
static uint32_t xg_bfirst, xg_bcount;
static XgTex *xg_btex;
static int xg_bsrc = -1;      /* render to texture: the target sampled */
static float xg_bxf[4];       /* and where the texture sits in it */
static float xg_bb[4];        /* the batch's vertices' bounds, target pixels: x0, y0, x1, y1 */

int rt_gpu_active(void) { return xg_active; }
int rt_gpu_scale(void) { return 1; }
int rt_gpu_capture_full(void) { return 0; }
float rt_gpu_aspect_squeeze(void) { return 1.0f; }
int rt_gpu_shown_fb(uint32_t addr) { (void)addr; return 0; }

/* ---- memory <-> A8R8G8B8 words ------------------------------------------------------------------------ */

static inline uint32_t xg_from_psp(const uint8_t *p, int fmt) {
    if (fmt == 3) return (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    uint32_t v = p[0] | (p[1] << 8), r, g, b, a;
    if (fmt == 0) {
        r = v & 31; g = (v >> 5) & 63; b = (v >> 11) & 31;
        r = (r << 3) | (r >> 2); g = (g << 2) | (g >> 4); b = (b << 3) | (b >> 2); a = 255;
    } else if (fmt == 1) {
        r = v & 31; g = (v >> 5) & 31; b = (v >> 10) & 31;
        r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2); a = v & 0x8000 ? 255 : 0;
    } else {
        r = (v & 15) * 17; g = ((v >> 4) & 15) * 17; b = ((v >> 8) & 15) * 17; a = ((v >> 12) & 15) * 17;
    }
    return a << 24 | r << 16 | g << 8 | b;
}

static inline void xg_to_psp(uint8_t *p, int fmt, uint32_t w) {
    uint32_t a = w >> 24, r = (w >> 16) & 255, g = (w >> 8) & 255, b = w & 255;
    if (fmt == 3) { p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b; p[3] = (uint8_t)a; return; }
    uint32_t v;
    if (fmt == 0) v = (r >> 3) | (g >> 2) << 5 | (b >> 3) << 11;
    else if (fmt == 1) v = (r >> 3) | (g >> 3) << 5 | (b >> 3) << 10 | (a >> 7) << 15;
    else v = (r >> 4) | (g >> 4) << 4 | (b >> 4) << 8 | (a >> 4) << 12;
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

/* ---- vertices ----------------------------------------------------------------------------------------- */

/* room for `bytes` in the ring: a half is reused only once the GPU is done with what was drawn from it */
static uint32_t xg_ring_take(uint32_t bytes) {
    const uint32_t half = XG_RING_BYTES / 2;
    uint32_t pos = xg_ring_pos;
    int h0 = pos >= half;
    if (pos + bytes > (h0 ? XG_RING_BYTES : half)) {  /* into the other half (or back to the start) */
        xg_half_fence[h0] = xsdk_gpu_fence();
        pos = h0 ? 0 : half;
        int h1 = !h0;
        if (xg_half_fence[h1]) xsdk_gpu_wait(xg_half_fence[h1], XG_WAIT_MS);
        xg_half_fence[h1] = 0;
    }
    xg_ring_pos = pos + bytes;
    return pos;
}

static uint64_t xg_us(void) { return rt_prof_us(); }  /* 0 in the frames not timed (rt_clock.h) */
static void xg_drain(void);  /* the draws queued for the renderer's thread done (below rt_gpu_draw_tl) */

static inline void xg_put(volatile uint32_t *d, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    *d = u;
}

/* ---- targets ------------------------------------------------------------------------------------------ */

static void xg_set_target(int i) {
    if (xg_cur == i) return;
    xg_sv = 0;  /* setting a target resets blending, depth, culling, the scissor */
    XgTarget *t = &xg_t[i];
    xsdk_gpu_set_target_at((uint32_t)t->w, (uint32_t)t->h, (uint32_t)t->tile, (uint32_t)(t->tile + t->tiles));
    xg_cur = i;
    xg_st.target_switches++;
}

static void xg_flush_batch(void);

static int xg_tex_for_target(XgTarget *t, XsdkTexture *tex, int *ok, uint32_t format) {
    if (*ok) return 1;
    if (!NT_SUCCESS(xsdk_texture_create(tex, format, (uint32_t)t->w, (uint32_t)t->h, 1, true))) {
        fprintf(stderr, "[gpu] no memory for a %dx%d resolve texture\n", t->w, t->h);
        return 0;
    }
    xsdk_texture_base_at_corner(tex);
    *ok = 1;
    return 1;
}

/* Target i's colour into its rtex, if something was drawn since the last time (no clears: eDRAM keeps it). */
static void xg_pend_flush(int i);
static int xg_resolve_color(int i) {
    XgTarget *t = &xg_t[i];
    xg_pend_flush(i);  /* memory's newer rectangles into eDRAM first */
    if (!xg_tex_for_target(t, &t->rtex, &t->rtex_ok, XSDK_FORMAT_A8R8G8B8)) return 0;
    if (t->rgen == t->gen) return 1;
    if (!t->resident) return 0;  /* parking resolved it: this doesn't happen */
    xg_set_target(i);
    static const float keep[4] = { 0, 0, 0, 0 };
    xsdk_gpu_resolve_target(0, &t->rtex, keep);
    xg_cur = -1;  /* a resolve undoes the target */
    t->rgen = t->gen;
    return 1;
}

static void xg_shadow_rows(XgTarget *t, int y0, int y1) {
    if (!t->shadow || y1 <= y0) return;
    memcpy(t->shadow + (size_t)y0 * t->pitch, rt_ptr(t->addr + (uint32_t)y0 * t->pitch), (size_t)(y1 - y0) * t->pitch);
}

/* What the GPU drew in target i goes back into PSP memory, the stencil into the alpha channel. */
static void xg_write_back(int i) {
    XgTarget *t = &xg_t[i];
    if (!t->dirty || (!t->resident && !t->parked)) { t->dirty = 0; return; }
    uint64_t t0 = xg_us();
    xg_flush_batch();
    if (!xg_resolve_color(i)) { t->dirty = 0; return; }
    int sten = t->stencil_used && t->fmt != 0 && xg_tex_for_target(t, &t->dtex, &t->dtex_ok, XSDK_FORMAT_D24S8);
    if (sten && t->resident) {  /* parked: dtex has it */
        xg_set_target(i);
        xsdk_gpu_resolve_depth_texture(&t->dtex);
        xg_cur = -1;
    }
    xsdk_gpu_wait(xsdk_gpu_fence(), XG_WAIT_MS);
    int y0 = t->dy0, y1 = t->dy1, x0 = t->dx0, x1 = t->dx1;
    if (y1 > t->h) y1 = t->h;
    if (x1 > t->w) x1 = t->w;
    if (y1 > y0 && x1 > x0) {
        size_t n = (size_t)(y1 - y0) * (size_t)t->w;
        xsdk_texture_download_rows(&t->rtex, 0, (uint32_t)y0, (uint32_t)(y1 - y0), xg_cpu, (uint32_t)t->w * 4);
        if (sten) {
            /* depth in the top 24 bits, stencil in the low 8 (docs/HARDWARE.md, depth resolves) */
            xsdk_texture_download_rows(&t->dtex, 0, (uint32_t)y0, (uint32_t)(y1 - y0), xg_cpu + n, (uint32_t)t->w * 4);
            for (size_t k = 0; k < n; k++) {
                uint32_t st = xg_cpu[n + k] & 0xFF, a;
                if (t->fmt == 1) a = st & 0x80 ? 0xFF : 0;
                else if (t->fmt == 2) a = (st >> 4) * 17;
                else a = st;
                xg_cpu[k] = (xg_cpu[k] & 0x00FFFFFFu) | a << 24;
            }
        }
        for (int y = y0; y < y1; y++) {
            const uint32_t *src = xg_cpu + (size_t)(y - y0) * (size_t)t->w;
            uint8_t *row = rt_ptr(t->addr + (uint32_t)y * t->pitch);
            for (int x = x0; x < x1; x++) xg_to_psp(row + x * t->bpp, t->fmt, src[x]);
        }
        xg_shadow_rows(t, y0, y1);
    }
    t->dirty = 0;
    t->stencil_used = 0;
    xg_st.writebacks++;
    RT_PROF_ADD(xg_st.us_wb, t0);
}

/* Draws [x0, x1) x [y0, y1) of what PSP memory holds for target i into its eDRAM colour (depth untouched). */
static void xg_load_rect(int i, int x0, int y0, int x1, int y1, int init_depth) {
    xg_sv = xg_vc_ok = 0;  /* its own shaders and states */
    XgTarget *t = &xg_t[i];
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > t->w) x1 = t->w;
    if (y1 > t->h) y1 = t->h;
    if (x1 <= x0 || y1 <= y0) return;
    uint64_t t0 = xg_us();
    xg_flush_batch();
    /* a place for the rectangle in the staging texture: the next on this shelf, a new shelf, or the next texture
     * (waited for only if the GPU still reads it from the last time round) */
    int rw = x1 - x0, rh = y1 - y0;
    if (xg_atlas_x + rw > XG_STAGE_W) { xg_atlas_x = 0; xg_atlas_y += xg_atlas_rowh; xg_atlas_rowh = 0; }
    if (xg_atlas_y + rh > XG_STAGE_H) {
        xg_stage_fence[xg_stage_ix] = xsdk_gpu_fence();
        xg_stage_ix = (xg_stage_ix + 1) % XG_STAGES;
        xg_atlas_x = xg_atlas_y = xg_atlas_rowh = 0;
        if (xg_stage_fence[xg_stage_ix] && !xsdk_gpu_fence_done(xg_stage_fence[xg_stage_ix])) {
            uint64_t w0 = xg_us();
            xsdk_gpu_wait(xg_stage_fence[xg_stage_ix], XG_WAIT_MS);
            RT_PROF_ADD(xg_st.us_wait, w0);
            xg_st.stage_waits++;
        }
    }
    int si = xg_stage_ix, ax = xg_atlas_x, ay = xg_atlas_y;
    xg_atlas_x += rw;
    if (rh > xg_atlas_rowh) xg_atlas_rowh = rh;
    XsdkTexture *stage = &xg_stages[si];
    xg_st.load_px += (uint64_t)rw * (uint64_t)rh;
    /* converted straight into the staging texture, the rectangle's texels alone */
    uint32_t any_alpha = 0;
    for (int y = y0; y < y1; y++) {
        const uint8_t *row = rt_ptr(t->addr + (uint32_t)y * t->pitch) + x0 * t->bpp;
        volatile uint32_t *o = stage->texels + (size_t)(ay + y - y0) * stage->pitch + ax;
        for (int x = 0; x < rw; x++, row += t->bpp) {
            uint32_t c = xg_from_psp(row, t->fmt);
            any_alpha |= c >> 24;
            o[x] = c;
        }
    }
    __asm__ volatile("sync" ::: "memory");
    xg_shadow_rows(t, y0, y1);
    xsdk_gpu_invalidate(stage->address + (uint32_t)ay * stage->pitch * 4u, (uint32_t)rh * stage->pitch * 4u);
    xg_set_target(i);
    /* a quad over the rectangle: clip-space corners and the staging texture's coordinates */
    /* half a pixel up and left: Xenos has pixel centres on whole coordinates (D3D9), the PSP on halves */
    float l = 2.0f * (x0 - 0.5f) / t->w - 1.0f, r = 2.0f * (x1 - 0.5f) / t->w - 1.0f;
    float top = 1.0f - 2.0f * (y0 - 0.5f) / t->h, bot = 1.0f - 2.0f * (y1 - 0.5f) / t->h;
    float u0 = (float)ax / XG_STAGE_W, u1 = (float)(ax + rw) / XG_STAGE_W;
    float v0 = (float)ay / XG_STAGE_H, v1 = (float)(ay + rh) / XG_STAGE_H;
    const float q[16] = { l, top, u0, v0,   r, top, u1, v0,   l, bot, u0, v1,   r, bot, u1, v1 };
    uint32_t off = xg_ring_take(sizeof(q));
    volatile uint32_t *d = xg_ring + off / 4;
    for (int k = 0; k < 16; k++) xg_put(d + k, q[k]);
    xsdk_gpu_invalidate(xg_ring_addr + off, sizeof(q));
    XsdkBlend b = { XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD, XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD,
                    XSDK_WRITE_ALL, false };
    XsdkBlendState bs;
    xsdk_gpu_blend_state(&bs, &b);
    xsdk_gpu_set_blend(&bs);
    /* on first use the depth and stencil start at 0 (as the PSP's z buffer after a clear) */
    XsdkDepthStencil ds;
    memset(&ds, 0, sizeof(ds));
    if (init_depth) {
        ds.depth_test = true;
        ds.depth_write = true;
        ds.depth_compare = XSDK_COMPARE_ALWAYS;
        ds.stencil_test = true;
        ds.stencil_compare = XSDK_COMPARE_ALWAYS;
        ds.stencil_fail = ds.stencil_depth_fail = ds.stencil_pass = XSDK_STENCIL_ZERO;
        ds.stencil_read_mask = ds.stencil_write_mask = 0xFF;
    }
    XsdkDepthStencilState dss;
    xsdk_gpu_depth_stencil_state(&dss, &ds);
    xsdk_gpu_set_depth_stencil(&dss);
    xsdk_gpu_set_scissor((uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0));
    xsdk_gpu_set_shaders(&xg_blit_vs, &xg_blit_ps);
    xsdk_built_shader_set_literals(&blit_vert);
    xsdk_built_shader_set_literals(&blit_frag);
    xsdk_gpu_set_texture(BLIT_FRAG_SAMPLER_0_0, stage, &xg_point);
    xsdk_gpu_set_vertices(0, xg_ring_addr + off, sizeof(q));
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
    /* the stencil from the alpha the PSP keeps it in: a pass a bit, each keeping the pixels with it */
    if (init_depth && t->fmt != 0 && any_alpha) {
        static const XsdkBlend nb = { XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD, XSDK_BLEND_ONE, XSDK_BLEND_ZERO,
                                      XSDK_BLEND_OP_ADD, 0, false };
        XsdkBlendState nbs;
        xsdk_gpu_blend_state(&nbs, &nb);
        xsdk_gpu_set_blend(&nbs);
        xsdk_gpu_set_shaders(&xg_blit_vs, &xg_sten_ps);
        xsdk_built_shader_set_literals(&blit_vert);
        xsdk_built_shader_set_literals(&stencil_frag);
        xsdk_gpu_set_texture(STENCIL_FRAG_SAMPLER_0_0, stage, &xg_point);
        int b0 = t->fmt == 1 ? 7 : t->fmt == 2 ? 4 : 0;
        for (int b = b0; b < 8; b++) {
            XsdkDepthStencil sd;
            memset(&sd, 0, sizeof(sd));
            sd.stencil_test = true;
            sd.stencil_compare = XSDK_COMPARE_ALWAYS;
            sd.stencil_fail = sd.stencil_depth_fail = XSDK_STENCIL_KEEP;
            sd.stencil_pass = XSDK_STENCIL_REPLACE;
            sd.stencil_reference = 0xFF;
            sd.stencil_read_mask = 0xFF;
            /* 5551: one bit for all 8; 4444: a nibble's bit for itself and its copy below */
            sd.stencil_write_mask = (uint8_t)(t->fmt == 1 ? 0xFF : t->fmt == 2 ? (1u << b) | (1u << (b - 4)) : 1u << b);
            XsdkDepthStencilState sds;
            xsdk_gpu_depth_stencil_state(&sds, &sd);
            xsdk_gpu_set_depth_stencil(&sds);
            const float bit[4] = { (float)(1 << b), 0, 0, 0 };
            xsdk_gpu_set_pixel_constants(STENCIL_FRAG_PUSH, bit, 1);
            xsdk_gpu_set_vertices(0, xg_ring_addr + off, sizeof(q));
            xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
        }
    }
    xg_st.loads++;
    RT_PROF_ADD(xg_st.us_load, t0);
}

/* Memory changed under target i (a transfer into it) in [x0, x1) x [y0, y1): loaded into eDRAM later, at once
 * before the target is next drawn to, sampled, resolved, read back or compared with memory. A game that streams
 * textures through VRAM inside a small target's rows writes the same rows many times a frame; each was a load (a
 * conversion, a draw and all the GPU state set again) and now those inside one already waiting are dropped. Memory
 * is read when the load happens, so it holds the last of the writes either way. */
static void xg_pend(int i, int x0, int y0, int x1, int y1) {
    XgTarget *t = &xg_t[i];
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > t->w) x1 = t->w;
    if (y1 > t->h) y1 = t->h;
    if (x1 <= x0 || y1 <= y0) return;
    if (i == xg_bt || i == xg_bsrc) xg_flush_batch();  /* the draws gathered came before the write */
    int n = 0;
    for (int k = 0; k < t->npend; k++) {
        const int16_t *p = t->pend[k];
        if (p[0] <= x0 && p[1] <= y0 && p[2] >= x1 && p[3] >= y1) { xg_st.pend_dropped++; return; }
    }
    for (int k = 0; k < t->npend; k++) {  /* those inside the new one go */
        const int16_t *p = t->pend[k];
        if (p[0] >= x0 && p[1] >= y0 && p[2] <= x1 && p[3] <= y1) { xg_st.pend_dropped++; continue; }
        if (n != k) memcpy(t->pend[n], p, sizeof(t->pend[0]));
        n++;
    }
    t->npend = n;
    if (t->npend == XG_PEND) xg_pend_flush(i);
    int16_t *q = t->pend[t->npend++];
    q[0] = (int16_t)x0; q[1] = (int16_t)y0; q[2] = (int16_t)x1; q[3] = (int16_t)y1;
}

static void xg_pend_flush(int i) {
    XgTarget *t = &xg_t[i];
    int n = t->npend;
    if (!n) return;
    t->npend = 0;
    if (!t->resident) return;  /* out of eDRAM: comes back from memory, or was parked after these were loaded */
    int16_t r[XG_PEND][4];
    memcpy(r, t->pend, (size_t)n * sizeof(r[0]));
    for (int k = 0; k < n; k++) xg_load_rect(i, r[k][0], r[k][1], r[k][2], r[k][3], 0);
}

/* What the CPU wrote into target i's memory since the shadow was taken goes into eDRAM; where the GPU had drawn
 * too, the CPU's pixels win (they came later, as far as anything here can tell). */
static void xg_check_cpu(int i) {
    XgTarget *t = &xg_t[i];
    xg_pend_flush(i);  /* the shadow up to date where transfers wrote */
    if (!t->shadow || (!t->resident && !t->parked) || t->checked == xg_frame + 1) return;
    t->checked = xg_frame + 1;
    const uint8_t *mem = rt_ptr(t->addr);
    /* the columns drawn only: beside them the rows hold the game's textures, which it rewrites as it likes */
    size_t cols = (size_t)t->uw * (size_t)t->bpp;
    if (!t->uh || !cols) return;
    int y0 = -1, y1 = 0;
    for (int y = 0; y < t->uh; y++)
        if (memcmp(mem + (size_t)y * t->pitch, t->shadow + (size_t)y * t->pitch, cols)) { if (y0 < 0) y0 = y; y1 = y + 1; }
    if (y0 < 0) return;
    size_t rows = (size_t)(y1 - y0) * t->pitch;
    if (t->dirty) {
        /* the CPU's rows and the shadow's, then memory gets the GPU's picture, then the CPU's pixels over it */
        uint8_t *cpu = (uint8_t *)malloc(rows * 2);
        if (cpu) {
            memcpy(cpu, mem + (size_t)y0 * t->pitch, rows);
            memcpy(cpu + rows, t->shadow + (size_t)y0 * t->pitch, rows);
            xg_st.wb_cpu++;
            xg_write_back(i);
            uint8_t *dst = rt_ptr(t->addr + (uint32_t)y0 * t->pitch);
            for (size_t k = 0; k < rows; k += (size_t)t->bpp)
                if (memcmp(cpu + k, cpu + rows + k, (size_t)t->bpp)) memcpy(dst + k, cpu + k, (size_t)t->bpp);
            free(cpu);
        }
    }
    if (t->resident) xg_load_rect(i, 0, y0, t->uw, y1, 0);
    else { t->parked = 0; xg_shadow_rows(t, y0, y1); }  /* memory has it all now: loaded from there when drawn */
    xg_st.cpu_writes++;
}

/* Target i out of eDRAM into GPU memory, colour and depth, with no wait for the GPU. */
static void xg_park(int i) {
    XgTarget *t = &xg_t[i];
    if (!t->resident) return;
    xg_flush_batch();
    if (xg_resolve_color(i) && xg_tex_for_target(t, &t->dtex, &t->dtex_ok, XSDK_FORMAT_D24S8)) {
        xg_set_target(i);
        xsdk_gpu_resolve_depth_texture(&t->dtex);
        t->parked = 1;
    } else {
        xg_write_back(i);  /* no memory for the textures: memory keeps it */
    }
    if (xg_cur == i) xg_cur = -1;
    xg_cur = -1;
    t->resident = 0;
    xg_st.parks++;
}

/* eDRAM tiles for target i, contiguous: colour then depth; targets drawn longest ago parked to make room. */
static int xg_edram_alloc(int i) {
    XgTarget *t = &xg_t[i];
    t->tiles = (int)xsdk_gpu_target_tiles((uint32_t)t->w, (uint32_t)t->h);
    int need = 2 * t->tiles;
    if (need > XSDK_EDRAM_TILES - (int)xg_tile0) return 0;
    for (;;) {
        /* first fit among the resident targets' ranges */
        int pos = (int)xg_tile0;
        for (int moved = 1; moved;) {
            moved = 0;
            for (int j = 0; j < XG_SLOTS; j++) {
                const XgTarget *o = &xg_t[j];
                if (j == i || !o->used || !o->resident) continue;
                if (pos < o->tile + 2 * o->tiles && pos + need > o->tile) { pos = o->tile + 2 * o->tiles; moved = 1; }
            }
        }
        if (pos + need <= XSDK_EDRAM_TILES) { t->tile = pos; return 1; }
        int victim = -1;
        uint64_t oldest = ~0ull;
        for (int j = 0; j < XG_SLOTS; j++) {
            const XgTarget *o = &xg_t[j];
            if (j == i || !o->used || !o->resident || j == xg_bt || j == xg_bsrc) continue;
            if (o->last < oldest) { oldest = o->last; victim = j; }
        }
        if (victim < 0) return 0;
        xg_park(victim);
    }
}

/* Target i in eDRAM to be drawn to: back from GPU memory, or from PSP memory (unless the draw clears it all). */
static int xg_make_resident(int i, int full_clear) {
    XgTarget *t = &xg_t[i];
    if (t->resident) return 1;
    xg_flush_batch();
    if (!xg_edram_alloc(i)) return 0;
    t->resident = 1;
    xg_cur = -1;
    if (t->parked) {
        xg_set_target(i);
        xg_sv = xg_vc_ok = 0;
        float q[16];
        const float l = -1.0f - 1.0f / t->w, r = 1.0f - 1.0f / t->w, tp = 1.0f + 1.0f / t->h, bt = -1.0f + 1.0f / t->h;
        const float v[16] = { l, tp, 0, 0,   r, tp, 1, 0,   l, bt, 0, 1,   r, bt, 1, 1 };
        memcpy(q, v, sizeof(q));
        uint32_t off = xg_ring_take(sizeof(q));
        volatile uint32_t *d = xg_ring + off / 4;
        for (int k = 0; k < 16; k++) xg_put(d + k, q[k]);
        xsdk_gpu_invalidate(xg_ring_addr + off, sizeof(q));
        static const XsdkBlend b = { XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD, XSDK_BLEND_ONE, XSDK_BLEND_ZERO,
                                     XSDK_BLEND_OP_ADD, XSDK_WRITE_ALL, false };
        XsdkBlendState bs;
        xsdk_gpu_blend_state(&bs, &b);
        xsdk_gpu_set_blend(&bs);
        XsdkDepthStencil ds;
        memset(&ds, 0, sizeof(ds));
        ds.depth_test = true;
        ds.depth_write = true;
        ds.depth_compare = XSDK_COMPARE_ALWAYS;
        ds.stencil_test = true;  /* the stencil isn't in a shader's reach: 0, as after a clear */
        ds.stencil_compare = XSDK_COMPARE_ALWAYS;
        ds.stencil_fail = ds.stencil_depth_fail = ds.stencil_pass = XSDK_STENCIL_ZERO;
        ds.stencil_read_mask = ds.stencil_write_mask = 0xFF;
        XsdkDepthStencilState dss;
        xsdk_gpu_depth_stencil_state(&dss, &ds);
        xsdk_gpu_set_depth_stencil(&dss);
        xsdk_gpu_set_scissor(0, 0, (uint32_t)t->w, (uint32_t)t->h);
        xsdk_gpu_set_shaders(&xg_blit_vs, &xg_rest_ps);
        xsdk_built_shader_set_literals(&blit_vert);
        xsdk_built_shader_set_literals(&restore_frag);
        xsdk_gpu_set_texture(RESTORE_FRAG_SAMPLER_0_0, &t->rtex, &xg_point);
        xsdk_gpu_set_texture(RESTORE_FRAG_SAMPLER_0_1, &t->dtex, &xg_point);
        xsdk_gpu_set_vertices(0, xg_ring_addr + off, sizeof(q));
        xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
        t->parked = 0;
        xg_st.restores++;
    } else if (!full_clear) {
        xg_st.load_new++;
        xg_load_rect(i, 0, 0, t->uw, t->uh, 1);
    } else {
        xg_shadow_rows(t, 0, t->h);
    }
    return 1;
}

/* Target i drawn down to row `rows`: the rows newly in it come from memory, if it's in eDRAM. */
static void xg_grow(int i, int cols, int rows) {
    XgTarget *t = &xg_t[i];
    if (rows > t->h) rows = t->h;
    if (cols > t->w) cols = t->w;
    if (cols > t->uw) {  /* the new columns of the rows drawn already */
        if (t->resident && t->uh) xg_load_rect(i, t->uw, 0, cols, t->uh, 1);
        t->uw = cols;
    }
    if (rows > t->uh) {
        if (t->resident) xg_load_rect(i, 0, t->uh, t->uw, rows, 1);
        else xg_shadow_rows(t, t->uh, rows);
        t->uh = rows;
    }
}

static void xg_free_target(XgTarget *t) {
    if (t->rtex_ok || t->dtex_ok) xsdk_gpu_wait(xsdk_gpu_fence(), XG_WAIT_MS);
    if (t->rtex_ok) xsdk_texture_free(&t->rtex);
    if (t->dtex_ok) xsdk_texture_free(&t->dtex);
    free(t->shadow);
    memset(t, 0, sizeof(*t));
}

/* The target a draw to fb_addr goes to (an existing one when the address lies inside it with the same pitch and
 * format), and the draw's offset in it. */
static int xg_target_for(uint32_t addr, uint32_t pitch, int bpp, int fmt, int *ox, int *oy) {
    for (int i = 0; i < XG_SLOTS; i++) {
        XgTarget *t = &xg_t[i];
        if (!t->used || t->pitch != pitch || t->bpp != bpp) continue;
        if (addr >= t->addr && addr < t->addr + (uint32_t)t->h * t->pitch) {
            uint32_t off = addr - t->addr;
            *oy = (int)(off / pitch);
            *ox = (int)(off % pitch) / bpp;
            if (t->fmt != fmt) {  /* the same memory read another way: from memory again */
                if (t->resident || t->parked) { xg_st.wb_target++; xg_write_back(i); }
                t->fmt = fmt;
                t->resident = t->parked = 0;
                if (xg_cur == i) xg_cur = -1;
                xg_st.load_fmt++;
            }
            return i;
        }
    }
    /* a new one, in a free slot or the one drawn longest ago */
    int best = -1;
    for (int i = 0; i < XG_SLOTS; i++)
        if (!xg_t[i].used) { best = i; break; }
    if (best < 0) {
        uint64_t oldest = ~0ull;
        for (int i = 0; i < XG_SLOTS; i++)
            if (i != xg_bt && i != xg_bsrc && xg_t[i].last < oldest) { oldest = xg_t[i].last; best = i; }
        if (xg_t[best].dirty) xg_st.wb_target++;
        xg_write_back(best);
        xg_free_target(&xg_t[best]);
        if (xg_cur == best) xg_cur = -1;
    }
    XgTarget *t = &xg_t[best];
    memset(t, 0, sizeof(*t));
    xg_st.new_targets++;
    t->used = 1;
    t->addr = addr;
    t->pitch = pitch;
    t->bpp = bpp;
    t->fmt = fmt;
    t->w = (int)(pitch / (uint32_t)bpp);
    if (t->w > 512) t->w = 512;
    /* the PSP screen's 272 rows: framebuffers sit 272 rows apart (0x04000000, 0x0408C000), so taller targets would
     * overlap the next one, and rows below are other data (display lists, textures) */
    t->h = 272;
    /* no rows past the end of VRAM (2 MB) or RAM (32 MB) */
    uint32_t left = (addr & 0x0F000000) == 0x04000000 ? 0x200000u - (addr & 0x1FFFFF) : 0x2000000u - (addr & 0x1FFFFFF);
    if ((uint32_t)t->h * pitch > left) t->h = (int)(left / pitch);
    if (t->h < 1) t->h = 1;
    t->shadow = (uint8_t *)malloc((size_t)t->h * pitch);
    *ox = *oy = 0;
    return best;
}

/* ---- textures and samplers ---------------------------------------------------------------------------- */

static XgTex *xg_tex_slot(uint64_t key) {
    uint32_t h = (uint32_t)(key ^ (key >> 29) ^ (key >> 47)) & (XG_TEX_SLOTS - 1);
    while (xg_tex[h].key && xg_tex[h].key != key) h = (h + 1) & (XG_TEX_SLOTS - 1);
    return &xg_tex[h];
}

/* textures not drawn with for a while go, every 2 seconds (after the GPU is done with them) */
static void xg_evict_textures(void) {
    if (xg_frame % 120 || xg_ntex < 256) return;
    int any = 0;
    for (int i = 0; i < XG_TEX_SLOTS; i++)
        if (xg_tex[i].key && xg_frame - xg_tex[i].used > 300) { any = 1; break; }
    if (!any) return;
    xsdk_gpu_wait(xsdk_gpu_fence(), XG_WAIT_MS);
    XgTex *old = xg_tex;
    xg_tex = (XgTex *)calloc(XG_TEX_SLOTS, sizeof(XgTex));
    xg_ntex = 0;
    for (int i = 0; i < XG_TEX_SLOTS; i++) {
        if (!old[i].key) continue;
        if (xg_frame - old[i].used > 300) { xsdk_texture_free(&old[i].tex); continue; }
        *xg_tex_slot(old[i].key) = old[i];
        xg_ntex++;
    }
    free(old);
}

int rt_gpu_texture_resident(uint64_t key) {
    xg_drain();
    if (!xg_active) return 1;
    XgTex *e = xg_tex_slot(key | 1);
    if (e->key) { e->used = xg_frame; return 1; }
    return 0;
}

void rt_gpu_texture_upload(uint64_t key, int w, int h, int levels, const uint32_t *rgba) {
    xg_drain();
    if (!xg_active || w <= 0 || h <= 0) return;
    if (xg_ntex >= XG_TEX_SLOTS * 3 / 4) { xg_frame += 120; xg_evict_textures(); }  /* full: drop the oldest */
    if (xg_ntex >= XG_TEX_SLOTS * 3 / 4) return;
    if (levels < 1) levels = 1;
    XgTex e;
    memset(&e, 0, sizeof(e));
    if (!NT_SUCCESS(xsdk_texture_create(&e.tex, XSDK_FORMAT_A8R8G8B8, (uint32_t)w, (uint32_t)h, (uint32_t)levels, true))) {
        fprintf(stderr, "[gpu] no memory for a %dx%d texture\n", w, h);
        return;
    }
    const uint32_t *src = rgba;
    for (int l = 0; l < levels; l++) {
        int lw = w >> l > 0 ? w >> l : 1, lh = h >> l > 0 ? h >> l : 1;
        uint32_t *o = xg_cpu;
        for (int i = 0; i < lw * lh && i < XG_STAGE_W * XG_STAGE_H; i++) {
            uint32_t c = src[i];  /* R in the low byte (rt_gesoft.c) -> 0xAARRGGBB */
            o[i] = (c & 0xFF000000u) | (c & 0xFFu) << 16 | (c & 0xFF00u) | ((c >> 16) & 0xFFu);
        }
        xsdk_texture_upload(&e.tex, (uint32_t)l, o, (uint32_t)lw * 4);
        src += (size_t)lw * (size_t)lh;
    }
    xsdk_gpu_invalidate(e.tex.address, e.tex.size_bytes);
    e.key = key | 1;
    e.used = xg_frame;
    e.levels = levels;
    *xg_tex_slot(e.key) = e;
    xg_ntex++;
    xg_st.tex_uploads++;
}

static const XsdkSamplerState *xg_sampler_for(const GpuDraw *d, int levels) {
    uint32_t key = (uint32_t)(d->minf & 1) | (uint32_t)(d->magf & 1) << 1 | (uint32_t)(d->mipf & 1) << 2 |
                   (uint32_t)(d->clampS & 1) << 3 | (uint32_t)(d->clampT & 1) << 4 | (uint32_t)(d->lodmode & 3) << 5 |
                   (uint32_t)(d->lodoff & 0x3FF) << 7 | (uint32_t)(levels - 1) << 17;
    for (int i = 0; i < xg_nsamp; i++)
        if (xg_samp[i].key == key) return &xg_samp[i].s;
    XsdkSampler s;
    memset(&s, 0, sizeof(s));
    s.min_filter = d->minf ? XSDK_FILTER_LINEAR : XSDK_FILTER_POINT;
    s.mag_filter = d->magf ? XSDK_FILTER_LINEAR : XSDK_FILTER_POINT;
    s.mip_filter = levels > 1 && d->mipf ? XSDK_FILTER_LINEAR : XSDK_FILTER_POINT;
    s.address_u = d->clampS ? XSDK_ADDRESS_CLAMP : XSDK_ADDRESS_WRAP;
    s.address_v = d->clampT ? XSDK_ADDRESS_CLAMP : XSDK_ADDRESS_WRAP;
    s.address_w = XSDK_ADDRESS_WRAP;
    float off = (float)d->lodoff / 16.0f;
    if (d->lodmode == 2) {  /* a constant level */
        int l = (int)(off + 0.5f);
        s.min_level = (uint32_t)(l < 0 ? 0 : l > levels - 1 ? levels - 1 : l);
        s.level_count = 1;
    } else {
        s.lod_bias = off < -15.9f ? -15.9f : off > 15.9f ? 15.9f : off;
        s.level_count = (uint32_t)levels;
    }
    XgSampler *e = xg_nsamp < (int)(sizeof(xg_samp) / sizeof(xg_samp[0])) ? &xg_samp[xg_nsamp++] : &xg_samp[0];
    e->key = key;
    xsdk_texture_sampler_state(&e->s, &s);
    return &e->s;
}

/* ---- drawing ------------------------------------------------------------------------------------------ */

static uint32_t xg_factor(int f, int is_dst, uint32_t fix, int *uses_const) {
    switch (f) {
    case 0: return is_dst ? XSDK_BLEND_SRC_COLOR : XSDK_BLEND_DST_COLOR;
    case 1: return is_dst ? XSDK_BLEND_ONE_MINUS_SRC_COLOR : XSDK_BLEND_ONE_MINUS_DST_COLOR;
    case 2: case 6: return XSDK_BLEND_SRC_ALPHA;            /* 6: 2 x src alpha (approximated, as on the PC) */
    case 3: case 7: return XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    case 4: case 8: return XSDK_BLEND_DST_ALPHA;
    case 5: case 9: return XSDK_BLEND_ONE_MINUS_DST_ALPHA;
    default:
        fix &= 0xFFFFFF;
        if (fix == 0) return XSDK_BLEND_ZERO;
        if (fix == 0xFFFFFF) return XSDK_BLEND_ONE;
        *uses_const = 1;
        return XSDK_BLEND_CONSTANT_COLOR;
    }
}
static const uint32_t xg_cmp[8] = {
    XSDK_COMPARE_NEVER, XSDK_COMPARE_ALWAYS, XSDK_COMPARE_EQUAL, XSDK_COMPARE_NOT_EQUAL,
    XSDK_COMPARE_LESS, XSDK_COMPARE_LESS_EQUAL, XSDK_COMPARE_GREATER, XSDK_COMPARE_GREATER_EQUAL,
};
static const uint32_t xg_op[6] = {
    XSDK_BLEND_OP_ADD, XSDK_BLEND_OP_SUBTRACT, XSDK_BLEND_OP_REVERSE_SUBTRACT,
    XSDK_BLEND_OP_MIN, XSDK_BLEND_OP_MAX, XSDK_BLEND_OP_ADD,  /* 5: absolute difference (approximated) */
};
static const uint32_t xg_sop[8] = {  /* keep, zero, replace, invert, increment, decrement */
    XSDK_STENCIL_KEEP, XSDK_STENCIL_ZERO, XSDK_STENCIL_REPLACE, XSDK_STENCIL_INVERT,
    XSDK_STENCIL_INCREMENT_CLAMP, XSDK_STENCIL_DECREMENT_CLAMP, XSDK_STENCIL_KEEP, XSDK_STENCIL_KEEP,
};

static void xg_color(uint32_t c, float *o) {
    for (int i = 0; i < 3; i++) o[i] = (float)((c >> (8 * i)) & 0xFF) / 255.0f;
    o[3] = 1.0f;
}

static void xg_flush_batch(void) {
    if (xg_bt < 0 || !xg_bcount) { xg_bt = -1; xg_bcount = 0; xg_bsrc = -1; xg_btl = 0; return; }
    const GpuDraw *d = &xg_bd;
    XgTarget *t = &xg_t[xg_bt];
    /* render to texture: the target sampled, resolved first (a resolve undoes the target, so before it is set) */
    int rtt = xg_bsrc >= 0 && xg_t[xg_bsrc].used && xg_resolve_color(xg_bsrc);
    xg_set_target(xg_bt);
    XgSig sig;
    memset(&sig, 0, sizeof(sig));
    memcpy(&sig.d, d, sizeof(*d));
    sig.tex = xg_btex;
    sig.tl = xg_btl;
    sig.cull = xg_btl ? xg_tl.cull : 0;
    sig.src = rtt ? xg_bsrc : -1;
    sig.sref = xg_bsref;
    sig.target = xg_bt;
    sig.ox = xg_box;
    sig.oy = xg_boy;
    memcpy(sig.xf, xg_bxf, sizeof(sig.xf));
    int same = xg_sv && !memcmp(&sig, &xg_sig, sizeof(sig));
    if (!same) {
        if (!(xg_sv && xg_sig.tl && sig.tl)) xg_vc_ok = 0;  /* another vertex shader's constants or literals since */
        xg_sig = sig;
        xg_sv = 1;
        xg_st.state_sets++;
    } else {
        xg_st.state_kept++;
    }
    /* blending */
    int uses_a = 0, uses_b = 0, srcfix = 0;
    uint32_t sf = XSDK_BLEND_ONE, df = XSDK_BLEND_ZERO, op = XSDK_BLEND_OP_ADD;
    float bc[4] = { 0, 0, 0, 1 };
    if (d->blend) {
        sf = xg_factor(d->bsrc, 0, d->fixa, &uses_a);
        df = xg_factor(d->bdst, 1, d->fixb, &uses_b);
        if (uses_a && uses_b) { srcfix = 1; sf = XSDK_BLEND_ONE; uses_a = 0; }
        xg_color(uses_a ? d->fixa : d->fixb, bc);
        op = xg_op[d->beq % 6];
    }
    uint32_t wmask = ((d->mask_rgb & 0xFF) != 0xFF ? XSDK_WRITE_RED : 0) | ((d->mask_rgb & 0xFF00) != 0xFF00 ? XSDK_WRITE_GREEN : 0) |
                     ((d->mask_rgb & 0xFF0000) != 0xFF0000 ? XSDK_WRITE_BLUE : 0) | (d->write_alpha ? XSDK_WRITE_ALPHA : 0);
    /* logic ops (after blending on the PSP, which games leave off with them) as blend factors on s and d, colour
     * only: binary s & d = s d, s | d = s + d (1 - s), s ^ d = s (1 - d) + d (1 - s) */
    float lop = 0;
    if (d->logic_on) {
        uint32_t S = XSDK_BLEND_ONE, Dd = XSDK_BLEND_ZERO;
        op = XSDK_BLEND_OP_ADD;
        uses_a = uses_b = srcfix = 0;
        switch (d->logic_op & 15) {
        case 0: lop = 1; break;                                                          /* clear */
        case 1: S = XSDK_BLEND_DST_COLOR; break;                                         /* and */
        case 2: S = XSDK_BLEND_ONE_MINUS_DST_COLOR; break;                               /* and reverse: s & ~d */
        case 4: S = XSDK_BLEND_ZERO; Dd = XSDK_BLEND_ONE_MINUS_SRC_COLOR; break;         /* and inverted: ~s & d */
        case 5: wmask &= XSDK_WRITE_ALPHA; break;                                        /* noop */
        case 6: S = XSDK_BLEND_ONE_MINUS_DST_COLOR; Dd = XSDK_BLEND_ONE_MINUS_SRC_COLOR; break;  /* xor */
        case 7: Dd = XSDK_BLEND_ONE_MINUS_SRC_COLOR; break;                              /* or */
        case 8: lop = 3; S = XSDK_BLEND_ONE_MINUS_DST_COLOR; break;                      /* nor: ~s & ~d */
        case 9: lop = 3; S = XSDK_BLEND_ONE_MINUS_DST_COLOR; Dd = XSDK_BLEND_ONE_MINUS_SRC_COLOR; break;  /* equiv: ~s ^ d */
        case 10: lop = 2; S = XSDK_BLEND_ONE_MINUS_DST_COLOR; break;                     /* invert: ~d */
        case 12: lop = 3; break;                                                         /* copy inverted */
        case 15: lop = 2; break;                                                         /* set */
        default: break;                                                                  /* copy (11, 13, 14 too) */
        }
        sf = S;
        df = Dd;
        xg_st.logic++;
    }
    if (!same) {
        XsdkBlend b = { sf, df, op, XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD, wmask, false };
        XsdkBlendState bs;
        xsdk_gpu_blend_state(&bs, &b);
        xsdk_gpu_set_blend(&bs);
        if (uses_a || uses_b) xsdk_gpu_set_blend_constants(bc);
    }
    /* the stencil written: its write-back goes into the alpha channel */
    if ((d->clear_stencil || d->stest) && (~d->skeep & 0xFF) && t->fmt != 0) t->stencil_used = 1;
    /* depth, and the stencil the PSP keeps in the alpha channel, in the depth-stencil buffer */
    if (!same) {
    XsdkDepthStencil ds;
    memset(&ds, 0, sizeof(ds));
    ds.depth_test = true;
    ds.depth_write = d->zwrite != 0;
    ds.depth_compare = xg_cmp[d->zfunc & 7];
    if (d->clear_stencil) {
        ds.stencil_test = true;
        ds.stencil_compare = XSDK_COMPARE_ALWAYS;
        ds.stencil_fail = ds.stencil_depth_fail = ds.stencil_pass = XSDK_STENCIL_REPLACE;
        ds.stencil_reference = (uint8_t)xg_bsref;
        ds.stencil_read_mask = 0xFF;
        ds.stencil_write_mask = (uint8_t)(~d->skeep & 0xFF);
    } else if (d->stest) {
        ds.stencil_test = true;
        ds.stencil_compare = xg_cmp[d->sfunc & 7];
        ds.stencil_fail = xg_sop[d->sfail & 7];
        ds.stencil_depth_fail = xg_sop[d->zfail & 7];
        ds.stencil_pass = xg_sop[d->zpass & 7];
        ds.stencil_reference = (uint8_t)(d->sref & 0xFF);
        ds.stencil_read_mask = (uint8_t)(d->smask & 0xFF);
        ds.stencil_write_mask = (uint8_t)(~d->skeep & 0xFF);
    }
    XsdkDepthStencilState dss;
    xsdk_gpu_depth_stencil_state(&dss, &ds);
    xsdk_gpu_set_depth_stencil(&dss);
    }
    /* scissor, inclusive on the PSP */
    int x1 = d->sx1 + xg_box, y1 = d->sy1 + xg_boy, x2 = d->sx2 + xg_box, y2 = d->sy2 + xg_boy;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > t->w - 1) x2 = t->w - 1;
    if (y2 > t->h - 1) y2 = t->h - 1;
    if (x2 < x1 || y2 < y1) { xg_bt = -1; xg_bcount = 0; xg_btl = 0; return; }
    if (!same) xsdk_gpu_set_scissor((uint32_t)x1, (uint32_t)y1, (uint32_t)(x2 - x1 + 1), (uint32_t)(y2 - y1 + 1));
    /* shaders and their constants */
    if (xg_btl) {
        if (!same) {
            xsdk_gpu_set_shaders(&xg_tl_vs, &xg_ge_ps);
            xsdk_built_shader_set_literals(&ge_tl_vert);
            xsdk_built_shader_set_literals(&ge_frag);
            xsdk_gpu_set_raster(&xg_raster[xg_tl.cull >= 0 && xg_tl.cull <= 2 ? xg_tl.cull : 0]);
        }
        /* the PSP's clip matrix, then its viewport, screen offset and this target's NDC (as ge.vert places a
         * pre-transformed vertex: x + 1/16 as gpu_vertex, half a pixel for Xenos's pixel centres), as one 4x4 */
        const float *m = xg_tl.m, *vp = xg_tl.vp;
        float W = (float)t->w, H = (float)t->h;
        float A[4][4] = {
            { 2.0f * vp[0] / W, 0, 0, (vp[3] - vp[6] + (float)xg_box - 0.4375f) * 2.0f / W - 1.0f },
            { 0, -2.0f * vp[1] / H, 0, 1.0f - (vp[4] - vp[7] + (float)xg_boy - 0.4375f) * 2.0f / H },
            { 0, 0, vp[2] / 65535.0f, vp[5] / 65535.0f },
            { 0, 0, 0, 1.0f },
        };
        float *mx = xg_tl.c + 8;
        for (int k = 0; k < 4; k++)
            for (int r = 0; r < 4; r++)
                mx[4 * k + r] = A[k][0] * m[r * 4 + 0] + A[k][1] * m[r * 4 + 1] + A[k][2] * m[r * 4 + 2] + A[k][3] * m[r * 4 + 3];
        /* the constants that changed since the last batch: the draw's (0-49), then the palette slots it uses */
        if (!xg_vc_ok) { memset(xg_vc, 0xFF, sizeof(xg_vc)); xg_vc_ok = 1; }
        for (int part = 0; part <= GPU_TL_SLOTS; part++) {
            const float *src = part == 0 ? xg_tl.c : xg_pal + 96 * (part - 1);
            int r0 = part == 0 ? 0 : GPU_TL_NONBONE + 24 * (part - 1), n = part == 0 ? GPU_TL_NONBONE : 24;
            if (part > 0 && (!(xg_tl.c[0] > 0.5f) || !(xg_pal_used & (1u << (part - 1))))) continue;
            const uint32_t *a = (const uint32_t *)src, *bv = (const uint32_t *)(xg_vc + 4 * r0);
            for (int r = 0; r < n;) {
                if (!memcmp(a + 4 * r, bv + 4 * r, 16)) { r++; continue; }
                int e = r + 1;
                while (e < n && memcmp(a + 4 * e, bv + 4 * e, 16)) e++;
                xsdk_gpu_set_vertex_constants(GE_TL_VERT_UNIFORM_0_0 + (uint32_t)(r0 + r), src + 4 * r, (uint32_t)(e - r));
                memcpy(xg_vc + 4 * (r0 + r), src + 4 * r, sizeof(float) * 4 * (size_t)(e - r));
                xg_st.vc_regs += (uint64_t)(e - r);
                r = e;
            }
        }
    } else if (!same) {
        xsdk_gpu_set_shaders(&xg_ge_vs, &xg_ge_ps);
        xsdk_built_shader_set_literals(&ge_vert);
        xsdk_built_shader_set_literals(&ge_frag);
        /* half a pixel up and left, as in xg_load_rect */
        const float vc[4] = { 2.0f / (float)t->w, 2.0f / (float)t->h, (float)xg_box - 0.5f, (float)xg_boy - 0.5f };
        xsdk_gpu_set_vertex_constants(GE_VERT_PUSH, vc, 1);
        xsdk_gpu_set_raster(&xg_raster[0]);
        xg_vc_ok = 0;
    }
    uint32_t fl = d->flags;
    int textured = (fl & GPU_F_TEX) && (xg_btex || rtt);
    float pc[9 * 4];
    memset(pc, 0, sizeof(pc));
    pc[0] = textured ? 1.0f : 0.0f;
    pc[1] = fl & GPU_F_RGBA ? 1.0f : 0.0f;
    pc[2] = fl & GPU_F_DOUBLE ? 1.0f : 0.0f;
    pc[3] = fl & GPU_F_PROJ ? 1.0f : 0.0f;
    pc[4] = fl & GPU_F_CLEAR ? 1.0f : 0.0f;
    pc[5] = fl & GPU_F_FOG ? 1.0f : 0.0f;
    pc[6] = fl & GPU_F_ZRANGE ? 1.0f : 0.0f;
    pc[7] = srcfix ? 1.0f : 0.0f;
    pc[8] = rtt && d->tex_fmt == 0 ? 1.0f : 0.0f;  /* a 565 target as texture: opaque */
    pc[9] = (float)d->texfunc;
    pc[10] = (float)(d->afunc & 7);
    pc[11] = (float)(d->aref & d->amask & 0xFF);
    xg_color(d->env, pc + 12);
    xg_color(d->fogcol, pc + 16);
    xg_color(d->fixa, pc + 20);
    pc[24] = (float)d->minz / 65535.0f;
    pc[25] = (float)d->maxz / 65535.0f;
    if (rtt) memcpy(pc + 28, xg_bxf, sizeof(xg_bxf));
    else { pc[28] = pc[29] = 1.0f; }
    pc[32] = lop;
    if (!same) {
        xsdk_gpu_set_pixel_constants(GE_FRAG_PUSH, pc, GE_FRAG_PUSH_REGISTERS);
        if (rtt) xsdk_gpu_set_texture(GE_FRAG_SAMPLER_0_0, &xg_t[xg_bsrc].rtex, xg_sampler_for(d, 1));
        else if (textured) xsdk_gpu_set_texture(GE_FRAG_SAMPLER_0_0, &xg_btex->tex, xg_sampler_for(d, xg_btex->levels));
        else xsdk_gpu_set_texture(GE_FRAG_SAMPLER_0_0, &xg_white, &xg_point);
    }
    if (xg_btl) {
        if (xg_arena_dhi > xg_arena_dlo) {  /* the vertices written since the last draw, in one go */
            __asm__ volatile("sync" ::: "memory");
            xsdk_gpu_invalidate(xg_arena_addr + xg_arena_dlo, xg_arena_dhi - xg_arena_dlo);
            xg_arena_dlo = ~0u;
            xg_arena_dhi = 0;
        }
        xsdk_gpu_invalidate(xg_ring_addr + xg_tl_ib, xg_tl_nidx * 4u);
        /* the part in use, at most what the fetch constant's size field holds: 24 bits of dwords, so 64 MB is 0
         * there. Xenia copies exactly that range of memory to the GPU before the draw: with the whole arena it copied
         * nothing and the vertices came out as whatever its copy held (geometry blown up across the screen) */
        uint32_t vbytes = xg_arena_used < 0xFFFFFFu * 4u ? xg_arena_used : 0xFFFFFFu * 4u;
        xsdk_gpu_set_vertices(0, xg_arena_addr, vbytes);
        xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, xg_ring_addr + xg_tl_ib, xg_tl_nidx, true);
        xg_btl = 0;
        xg_st.tl_batches++;
    } else {
        uint32_t bytes = xg_bcount * XG_VTX_FLOATS * 4;
        xsdk_gpu_invalidate(xg_ring_addr + xg_bfirst, bytes);
        xsdk_gpu_set_vertices(0, xg_ring_addr + xg_bfirst, bytes);
        xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, xg_bcount);
    }
    /* what is newer in eDRAM than in memory: what the triangles cover, inside the scissor */
    {
        int bx0 = (int)floorf(xg_bb[0]) - 1, by0 = (int)floorf(xg_bb[1]) - 1;
        int bx1 = (int)ceilf(xg_bb[2]) + 1, by1 = (int)ceilf(xg_bb[3]) + 1;
        if (bx0 > x1) x1 = bx0;
        if (by0 > y1) y1 = by0;
        if (bx1 - 1 < x2) x2 = bx1 - 1;
        if (by1 - 1 < y2) y2 = by1 - 1;
    }
    if (x2 < x1 || y2 < y1) { xg_bt = -1; xg_bcount = 0; t->gen++; return; }
    if (!t->dirty) { t->dx0 = x1; t->dy0 = y1; t->dx1 = x2 + 1; t->dy1 = y2 + 1; }
    else {
        if (x1 < t->dx0) t->dx0 = x1;
        if (y1 < t->dy0) t->dy0 = y1;
        if (x2 + 1 > t->dx1) t->dx1 = x2 + 1;
        if (y2 + 1 > t->dy1) t->dy1 = y2 + 1;
    }
    t->dirty = 1;
    t->gen++;
    if (rtt) xg_st.rtt++;
    xg_st.batches++;
    xg_bt = -1;
    xg_bcount = 0;
}

void rt_gpu_draw(const GpuDraw *d, const GpuVertex *v, uint32_t n) {
    xg_drain();
    if (!xg_active || !n) return;
    uint64_t t0 = xg_us();
    int bpp = d->fb_fmt == 3 ? 4 : 2, ox, oy;
    uint32_t pitch = (d->fb_stride ? d->fb_stride : 512) * (uint32_t)bpp;
    int ti = xg_target_for(d->fb_addr, pitch, bpp, (int)d->fb_fmt, &ox, &oy);
    XgTarget *t = &xg_t[ti];
    if (t->last != xg_frame) xg_check_cpu(ti);  /* the frame's first draw here: anything the CPU wrote? */
    {
        float mx = -1e9f, my = -1e9f;
        for (uint32_t i = 0; i < n; i++) {
            if (v[i].x > mx) mx = v[i].x;
            if (v[i].y > my) my = v[i].y;
        }
        int right = (int)ceilf(mx) + 1, bottom = (int)ceilf(my) + 1;
        if (right > d->sx2 + 1) right = d->sx2 + 1;
        if (bottom > d->sy2 + 1) bottom = d->sy2 + 1;
        if (right + ox > t->uw || bottom + oy > t->uh) {
            if (t->resident) xg_flush_batch();
            xg_grow(ti, right + ox > t->uw ? right + ox : t->uw, bottom + oy > t->uh ? bottom + oy : t->uh);
        }
    }
    XgTex *tex = NULL;
    int src = -1;
    float xf[4] = { 1, 1, 0, 0 };
    if (d->textured && d->tex_target) {
        /* render to texture: the target holding it, and the texture's place in it */
        for (int i = 0; i < XG_SLOTS; i++) {
            XgTarget *s2 = &xg_t[i];
            if (!s2->used || (!s2->resident && !s2->parked) || s2->pitch != d->tex_pitch || s2->bpp != d->tex_bpp || d->tex_addr < s2->addr) continue;
            uint32_t off = d->tex_addr - s2->addr;
            if (off / s2->pitch >= (uint32_t)s2->uh) continue;
            src = i;
            xf[0] = (float)d->tex_w / (float)s2->w;
            xf[1] = (float)d->tex_h / (float)s2->h;
            xf[2] = (float)((off % s2->pitch) / (uint32_t)s2->bpp) / (float)s2->w;
            xf[3] = (float)(off / s2->pitch) / (float)s2->h;
            break;
        }
    } else if (d->textured) {
        XgTex *e = xg_tex_slot(d->tex_key | 1);
        if (e->key) { tex = e; e->used = xg_frame; }
    }
    int sref = d->clear_stencil ? v[0].c0[3] : 0;
    const uint32_t half = XG_RING_BYTES / 2, bytes = n * XG_VTX_FLOATS * 4;
    uint32_t off;
    /* same state as the batch being gathered, into the same target, its vertices next in the same half: one draw */
    if (!xg_btl && xg_bt == ti && xg_box == ox && xg_boy == oy && xg_btex == tex && xg_bsref == sref && xg_bsrc == src && src != ti &&
        xg_bfirst + xg_bcount * XG_VTX_FLOATS * 4 == xg_ring_pos &&
        xg_ring_pos + bytes <= (xg_bfirst < half ? half : XG_RING_BYTES) && !memcmp(&xg_bd, d, sizeof(*d))) {
        off = xg_ring_pos;
        xg_ring_pos += bytes;
    } else {
        xg_flush_batch();
        if (!t->resident) {
            int full_clear = (d->flags & GPU_F_CLEAR) && d->sx1 + ox <= 0 && d->sy1 + oy <= 0 &&
                             d->sx2 + ox >= t->w - 1 && d->sy2 + oy >= t->uh - 1;
            if (!xg_make_resident(ti, full_clear)) return;
        }
        xg_pend_flush(ti);
        if (src >= 0) xg_pend_flush(src);
        memcpy(&xg_bd, d, sizeof(*d));
        xg_bt = ti;
        xg_box = ox;
        xg_boy = oy;
        xg_btex = tex;
        xg_bsref = sref;
        xg_bsrc = src;
        memcpy(xg_bxf, xf, sizeof(xf));
        off = xg_bfirst = xg_ring_take(bytes);
        xg_bcount = 0;
        xg_bb[0] = xg_bb[1] = 1e9f;
        xg_bb[2] = xg_bb[3] = -1e9f;
    }
    volatile uint32_t *o = xg_ring + off / 4;
    for (uint32_t i = 0; i < n; i++, o += XG_VTX_FLOATS) {
        const GpuVertex *p = &v[i];
        float bx = p->x + (float)ox, by = p->y + (float)oy;
        if (bx < xg_bb[0]) xg_bb[0] = bx;
        if (by < xg_bb[1]) xg_bb[1] = by;
        if (bx > xg_bb[2]) xg_bb[2] = bx;
        if (by > xg_bb[3]) xg_bb[3] = by;
        xg_put(o + 0, p->x); xg_put(o + 1, p->y); xg_put(o + 2, p->z); xg_put(o + 3, p->w);
        for (int k = 0; k < 4; k++) xg_put(o + 4 + k, p->c0[k] / 255.0f);
        xg_put(o + 8, p->s); xg_put(o + 9, p->t); xg_put(o + 10, p->q); xg_put(o + 11, p->fog);
        for (int k = 0; k < 4; k++) xg_put(o + 12 + k, p->c1[k] / 255.0f);
    }
    xg_bcount += n;
    t->last = xg_frame;
    xg_st.draws++;
    xg_st.verts += n;
    RT_PROF_ADD(xg_st.us_draw, t0);
}

int rt_gpu_tl_supported(void) { return xg_active && xg_tl_ok; }

float *rt_gpu_tl_alloc(uint32_t nverts, uint32_t *first) {
    xg_drain();
    uint32_t bytes = nverts * GPU_TL_FLOATS * 4u;
    if (!xg_arena || xg_arena_used + bytes > XG_ARENA_BYTES) return NULL;
    float *p = (float *)(xg_arena + xg_arena_used);
    *first = xg_arena_used / (GPU_TL_FLOATS * 4u);
    xg_arena_used += bytes;
    return p;
}

void rt_gpu_tl_written(uint32_t first, uint32_t nverts) {
    xg_drain();
    uint32_t a = first * GPU_TL_FLOATS * 4u, e = a + nverts * GPU_TL_FLOATS * 4u;
    if (a < xg_arena_dlo) xg_arena_dlo = a;
    if (e > xg_arena_dhi) xg_arena_dhi = e;
}

void rt_gpu_tl_reset(void) {
    xg_drain();
    xg_flush_batch();
    xsdk_gpu_wait(xsdk_gpu_fence(), XG_WAIT_MS);  /* nothing in flight reads the vertices any more */
    xg_arena_used = 0;
    xg_arena_dlo = ~0u;
    xg_arena_dhi = 0;
}

/* A draw transformed on the GPU (ge_tl.vert), its vertices in the arena: set up as rt_gpu_draw's, the scissor
 * standing for its triangles' bounds; joined to the batch before it when only its bones differ (each piece's bones
 * in its own palette slot) or, unskinned, when nothing does. */
static void xg_draw_tl_now(const GpuDraw *d, const GpuTL *tl, int slot, const uint32_t *idx, uint32_t nidx) {
    if (!xg_active || !nidx) return;
    uint64_t t0 = xg_us();
    int ox, oy, ti, src = -1;
    XgTex *tex = NULL;
    float xf[4] = { 1, 1, 0, 0 };
    XgTarget *t;
    if (tl->gen && tl->gen == xg_tl.gen && xg_bt >= 0 && xg_btl) {
        /* the batch's draw state (rt_gesoft.c's gen): its target, offset, texture; nothing to grow or check */
        ti = xg_bt; ox = xg_box; oy = xg_boy; tex = xg_btex; src = xg_bsrc;
        memcpy(xf, xg_bxf, sizeof(xf));
        t = &xg_t[ti];
    } else {
        int bpp = d->fb_fmt == 3 ? 4 : 2;
        uint32_t pitch = (d->fb_stride ? d->fb_stride : 512) * (uint32_t)bpp;
        ti = xg_target_for(d->fb_addr, pitch, bpp, (int)d->fb_fmt, &ox, &oy);
        t = &xg_t[ti];
        if (t->last != xg_frame) xg_check_cpu(ti);
        if (d->sx2 + 1 + ox > t->uw || d->sy2 + 1 + oy > t->uh) {
            xg_flush_batch();
            xg_grow(ti, d->sx2 + 1 + ox > t->uw ? d->sx2 + 1 + ox : t->uw, d->sy2 + 1 + oy > t->uh ? d->sy2 + 1 + oy : t->uh);
        }
        if (d->textured && d->tex_target) {
            for (int i = 0; i < XG_SLOTS; i++) {
                XgTarget *s2 = &xg_t[i];
                if (!s2->used || (!s2->resident && !s2->parked) || s2->pitch != d->tex_pitch || s2->bpp != d->tex_bpp || d->tex_addr < s2->addr) continue;
                uint32_t off = d->tex_addr - s2->addr;
                if (off / s2->pitch >= (uint32_t)s2->uh) continue;
                src = i;
                xf[0] = (float)d->tex_w / (float)s2->w;
                xf[1] = (float)d->tex_h / (float)s2->h;
                xf[2] = (float)((off % s2->pitch) / (uint32_t)s2->bpp) / (float)s2->w;
                xf[3] = (float)(off / s2->pitch) / (float)s2->h;
                break;
            }
        } else if (d->textured) {
            XgTex *e = xg_tex_slot(d->tex_key | 1);
            if (e->key) { tex = e; e->used = xg_frame; }
        }
    }
    int skinned = tl->c[0] > 0.5f;
    if (slot < 0 || slot >= GPU_TL_SLOTS) slot = 0;
    /* the batch before: the same everything but the bones, room for the indices, the slot free */
    static int use_join = -1;
    if (use_join < 0) { const char *ev = getenv("RT_TL_JOIN"); use_join = !(ev && atoi(ev) == 0); }
    int join = use_join && xg_btl && xg_bt == ti && xg_box == ox && xg_boy == oy && xg_btex == tex && xg_bsrc == src && src != ti &&
               xg_tl_nidx + nidx <= xg_tl_icap && (!skinned || !(xg_pal_used & (1u << slot))) && tl->cull == xg_tl.cull &&
               ((tl->gen && tl->gen == xg_tl.gen) ||  /* the same draw state and constants, as rt_gesoft.c made them */
                (!memcmp(&xg_bd, d, sizeof(*d)) && !memcmp(tl->c, xg_tl.c, 8 * sizeof(float)) &&
                 !memcmp(tl->c + 24, xg_tl.c + 24, (GPU_TL_NONBONE * 4 - 24) * sizeof(float)) &&
                 !memcmp(tl->m, xg_tl.m, sizeof(tl->m)) && !memcmp(tl->vp, xg_tl.vp, sizeof(tl->vp))));
    if (!join) {
        xg_flush_batch();
        if (!t->resident && !xg_make_resident(ti, 0)) return;
        xg_pend_flush(ti);
        if (src >= 0) xg_pend_flush(src);
        memcpy(&xg_bd, d, sizeof(*d));
        memcpy(&xg_tl, tl, sizeof(*tl));
        xg_bt = ti;
        xg_box = ox;
        xg_boy = oy;
        xg_btex = tex;
        xg_bsref = 0;
        xg_bsrc = src;
        memcpy(xg_bxf, xf, sizeof(xf));
        xg_btl = 1;
        xg_pal_used = 0;
        xg_tl_icap = nidx > 3072 ? nidx : 3072;
        xg_tl_ib = xg_ring_take(xg_tl_icap * 4u);
        xg_tl_nidx = 0;
        xg_bfirst = xg_tl_ib;
        xg_bb[0] = xg_bb[1] = -1e9f;  /* the scissor bounds what it draws */
        xg_bb[2] = xg_bb[3] = 1e9f;
    }
    if (skinned) {
        memcpy(xg_pal + 96 * slot, tl->c + 4 * GPU_TL_NONBONE, 96 * sizeof(float));
        xg_pal_used |= 1u << slot;
    }
    volatile uint32_t *io = xg_ring + (xg_tl_ib + xg_tl_nidx * 4u) / 4;
    for (uint32_t i = 0; i < nidx; i++) io[i] = idx[i];
    xg_tl_nidx += nidx;
    xg_bcount = xg_tl_nidx;
    t->last = xg_frame;
    xg_st.draws++;
    xg_st.tl_draws++;
    xg_st.tl_tris += nidx / 3;
    RT_PROF_ADD(xg_st.us_draw, t0);
}

/* ---- memory shared with the CPU ----------------------------------------------------------------------- */

/* targets whose memory overlaps [a0, a1) */
#define XG_OVERLAPS(t, a0, a1) ((t)->used && (t)->uh && (a0) < (t)->addr + (uint32_t)(t)->uh * (t)->pitch && (a1) > (t)->addr)

/* A texture in a target the GPU has: sampled from there (rt_gpu_draw); one that only overlaps a target, or in another
 * layout, is decoded from memory once what the GPU drew is written back. */

/* ---- the renderer on its own thread --------------------------------------------------------------------- */
/* The T&L draws (11 000 a frame in play, nearly all the GE thread's draws) go through a queue to a thread of their
 * own, on another core: the GE thread goes on with the display list while this one joins the draws and feeds the
 * GPU. Everything else the renderer does stays on the caller's thread after the queue is empty (xg_drain): the GE
 * thread then has the renderer to itself, as before, so its answers (a texture a target, room for vertices) are
 * those it had. The renderer's thread is faster than the GE's, so the queue is short and a drain short.
 * RT_GPU_ASYNC=0 (--gpu-sync): no thread. RT_GPU_HWTHREAD: its hardware thread (4). */
#define XQ_BYTES (2u << 20)
static uint32_t *xq_buf;                    /* XQ_BYTES of entries, in words */
static volatile uint32_t xq_head, xq_tail;  /* bytes queued, bytes done: they only grow (mod 2^32) */
static int xq_on;
static volatile int xq_quit, xq_gone;
static uint32_t xq_last_gen;                /* the gen of the last draw queued with its state */
static uint64_t xq_wait_us, xq_drains, xq_waited, xq_queued, xq_full, xq_f0;
#define XQ_WRAP 0xFFFFFFFFu                 /* the rest of the buffer unused: the next entry is at its start */
enum { XQ_STATE = 1, XQ_BONES = 2 };
static void xq_cpu_relax(void) { __asm__ volatile("or 1,1,1; or 2,2,2" ::: "memory"); }  /* low then normal priority */

static void *xq_main(void *arg) {
    (void)arg;
    const char *e = getenv("RT_GPU_HWTHREAD");
    int hw = e ? atoi(e) : 4;
    uint32_t was = xsdk_thread_hardware_thread();
    if (hw >= 0 && hw < 6 && NT_SUCCESS(xsdk_thread_move((uint32_t)hw)))
        printf("[gpu] renderer thread on hardware thread %u (was %u)\n", xsdk_thread_hardware_thread(), was);
    static GpuDraw d;
    static GpuTL tl;
    uint32_t idle = 0;
    for (;;) {
        uint32_t head = __atomic_load_n(&xq_head, __ATOMIC_ACQUIRE), tail = xq_tail;
        if (head == tail) {
            if (xq_quit) break;
            if (++idle < 200000) { xq_cpu_relax(); continue; }
            struct timespec ts = { 0, 200000 };  /* nothing for a while (between frames, menus): sleep a little */
            nanosleep(&ts, NULL);
            continue;
        }
        idle = 0;
        while (tail != head) {
            uint32_t *w = xq_buf + (tail % XQ_BYTES) / 4;
            if (w[0] == XQ_WRAP) { tail += XQ_BYTES - tail % XQ_BYTES; continue; }
            uint32_t nidx = w[0] & 0xFFFFFFu, flags = w[0] >> 24, slot = w[1], n = 2;
            if (flags & XQ_STATE) {
                memcpy(&d, w + n, sizeof(d)); n += (sizeof(d) + 3) / 4;
                memcpy(&tl, w + n, sizeof(tl)); n += (sizeof(tl) + 3) / 4;
            } else if (flags & XQ_BONES) {
                memcpy(tl.c + 4 * GPU_TL_NONBONE, w + n, 96 * sizeof(float)); n += 96;
            }
            xg_draw_tl_now(&d, &tl, (int)slot, w + n, nidx);
            n += nidx;
            tail += n * 4;
        }
        __atomic_store_n(&xq_tail, tail, __ATOMIC_RELEASE);
    }
    xq_gone = 1;
    return NULL;
}

static void xq_start(void) {
    const char *e = getenv("RT_GPU_ASYNC");
    if (e && atoi(e) == 0) { printf("[gpu] draws on the GE's thread\n"); return; }
    xq_buf = (uint32_t *)malloc(XQ_BYTES);
    if (!xq_buf) return;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256u << 10);
    pthread_t t;
    if (pthread_create(&t, &at, xq_main, NULL)) { free(xq_buf); xq_buf = NULL; }
    else { pthread_detach(t); xq_on = 1; }
    pthread_attr_destroy(&at);
    printf("[gpu] T&L draws %s\n", xq_on ? "on the renderer's own thread (queued by the GE's)" : "on the GE's thread");
}

/* Until the renderer's thread has done every draw queued; then the renderer is the caller's */
static void xg_drain(void) {
    if (!xq_on) return;
    xq_drains++;
    uint32_t head = xq_head;
    if (__atomic_load_n(&xq_tail, __ATOMIC_ACQUIRE) == head) return;
    uint64_t t0 = rt_clock_us();
    xq_waited++;
    while (__atomic_load_n(&xq_tail, __ATOMIC_ACQUIRE) != head) xq_cpu_relax();
    xq_wait_us += rt_clock_us() - t0;
}

/* room for `bytes` in one piece; the words where they go */
static uint32_t *xq_room(uint32_t bytes) {
    uint32_t head = xq_head, at = head % XQ_BYTES;
    if (at + bytes > XQ_BYTES) {  /* no room before the end: the rest skipped */
        uint32_t skip = XQ_BYTES - at;
        while (XQ_BYTES - (head - __atomic_load_n(&xq_tail, __ATOMIC_ACQUIRE)) < skip + bytes) { xq_full++; xq_cpu_relax(); }
        xq_buf[at / 4] = XQ_WRAP;
        head += skip;
        __atomic_store_n(&xq_head, head, __ATOMIC_RELEASE);
        at = 0;
    }
    while (XQ_BYTES - (head - __atomic_load_n(&xq_tail, __ATOMIC_ACQUIRE)) < bytes) { xq_full++; xq_cpu_relax(); }
    return xq_buf + at / 4;
}

void rt_gpu_draw_tl(const GpuDraw *d, const GpuTL *tl, int slot, const uint32_t *idx, uint32_t nidx) {
    if (!xq_on) { xg_draw_tl_now(d, tl, slot, idx, nidx); return; }
    if (!xg_active || !nidx) return;
    if (nidx > 0xFFFFFFu || nidx * 4u > XQ_BYTES / 4) {  /* too big for the queue: here, the next queued with its state */
        xg_drain();
        xg_draw_tl_now(d, tl, slot, idx, nidx);
        xq_last_gen = 0;
        return;
    }
    uint32_t flags = 0, n = 2;
    if (!tl->gen || tl->gen != xq_last_gen) { flags = XQ_STATE; n += (sizeof(*d) + 3) / 4 + (sizeof(*tl) + 3) / 4; }
    else if (tl->c[0] > 0.5f) { flags = XQ_BONES; n += 96; }
    xq_last_gen = tl->gen;
    uint32_t bytes = (n + nidx) * 4u;
    uint32_t *w = xq_room(bytes);
    w[0] = nidx | flags << 24;
    w[1] = (uint32_t)slot;
    uint32_t k = 2;
    if (flags & XQ_STATE) {
        memcpy(w + k, d, sizeof(*d)); k += (sizeof(*d) + 3) / 4;
        memcpy(w + k, tl, sizeof(*tl)); k += (sizeof(*tl) + 3) / 4;
    } else if (flags & XQ_BONES) {
        memcpy(w + k, tl->c + 4 * GPU_TL_NONBONE, 96 * sizeof(float)); k += 96;
    }
    memcpy(w + k, idx, nidx * 4u);
    xq_queued++;
    __atomic_store_n(&xq_head, xq_head + bytes, __ATOMIC_RELEASE);
}

int rt_gpu_texture_is_target(uint32_t addr, uint32_t pitch, int bpp) {
    xg_drain();
    if (!xg_active) return 0;
    static int no_rtt = -1;  /* --gpu-no-rtt: targets sampled from memory after a write-back (diagnosis) */
    if (no_rtt < 0) {
        const char *e = getenv("RT_GPU_NO_RTT");
        no_rtt = e && atoi(e) != 0;
        if (no_rtt) printf("[gpu] targets used as textures go through memory\n");
    }
    for (int i = 0; !no_rtt && i < XG_SLOTS; i++) {
        XgTarget *t = &xg_t[i];
        if (t->used && (t->resident || t->parked) && t->pitch == pitch && t->bpp == bpp && addr >= t->addr &&
            (addr - t->addr) / pitch < (uint32_t)t->uh && (int)((addr - t->addr) % pitch) / bpp < t->uw) {
            xg_check_cpu(i);
            return 1;
        }
    }
    uint32_t end = addr + (pitch ? pitch : 1) * 512u;
    for (int i = 0; i < XG_SLOTS; i++)
        if (XG_OVERLAPS(&xg_t[i], addr, end) && xg_t[i].dirty) { xg_st.wb_tex++; xg_write_back(i); }
    return 0;
}

void rt_gpu_sync_span(uint32_t addr, uint32_t size) {
    xg_drain();
    if (!xg_active) return;
    for (int i = 0; i < XG_SLOTS; i++)
        if (XG_OVERLAPS(&xg_t[i], addr, addr + size) && xg_t[i].dirty) { xg_st.wb_sync++; xg_write_back(i); }
}

/* Whether the bytes [s, e) touch columns [x0, x1) of rows [y0, y1) of target t. */
static int xg_span_hits(const XgTarget *t, uint32_t s, uint32_t e, int x0, int y0, int x1, int y1) {
    if (x1 <= x0 || y1 <= y0 || e <= s) return 0;
    uint32_t base = t->addr;
    if (e <= base + (uint32_t)y0 * t->pitch + (uint32_t)(x0 * t->bpp) ||
        s >= base + (uint32_t)(y1 - 1) * t->pitch + (uint32_t)(x1 * t->bpp))
        return 0;
    int r0 = s < base ? 0 : (int)((s - base) / t->pitch), r1 = (int)((e - 1 - base) / t->pitch);
    if (r0 < y0) r0 = y0;
    if (r1 > y1 - 1) r1 = y1 - 1;
    for (int r = r0; r <= r1; r++) {
        uint32_t rs = base + (uint32_t)r * t->pitch + (uint32_t)(x0 * t->bpp), re = base + (uint32_t)r * t->pitch + (uint32_t)(x1 * t->bpp);
        if (s < re && e > rs) return 1;
    }
    return 0;
}

/* Whether the w x h rectangle at (x, y) of the image at addr (pitch bytes a row; 0: one run) touches that part of t. */
static int xg_rect_hits(const XgTarget *t, uint32_t addr, uint32_t pitch, int x, int y, int w, int h, int bpp,
                        int x0, int y0, int x1, int y1) {
    if (!t->used) return 0;
    if (!pitch) return xg_span_hits(t, addr + (uint32_t)(x * bpp), addr + (uint32_t)((x + w) * bpp), x0, y0, x1, y1);
    uint32_t first = addr + (uint32_t)y * pitch + (uint32_t)(x * bpp), last = first + (uint32_t)(h - 1) * pitch + (uint32_t)(w * bpp);
    if (!xg_span_hits(t, first, last, x0, y0, x1, y1)) return 0;  /* the whole extent misses */
    for (int r = 0; r < h; r++) {
        uint32_t a = first + (uint32_t)r * pitch;
        if (xg_span_hits(t, a, a + (uint32_t)(w * bpp), x0, y0, x1, y1)) return 1;
    }
    return 0;
}

static void xg_span(uint32_t base, uint32_t pitch, int x, int y, int w, int h, int bpp, uint32_t *a0, uint32_t *a1) {
    *a0 = base + (uint32_t)y * pitch + (uint32_t)(x * bpp);
    *a1 = base + (uint32_t)(y + h - 1) * pitch + (uint32_t)((x + w) * bpp);
}

/* The target holding a w x h rectangle at (x, y) of the image at addr (pitch bytes a row), and the rectangle's place
 * in it; -1 if none holds it whole. */
static int xg_find(uint32_t addr, uint32_t pitch, int bpp, int x, int y, int w, int h, int *tx, int *ty, int drawn) {
    for (int i = 0; i < XG_SLOTS; i++) {
        const XgTarget *t = &xg_t[i];
        int rows = drawn ? t->uh : t->h;
        if (!t->used || t->pitch != pitch || t->bpp != bpp || addr < t->addr) continue;
        uint32_t off = addr - t->addr;
        if (off / pitch >= (uint32_t)rows) continue;
        int x0 = (int)(off % pitch) / bpp + x, y0 = (int)(off / pitch) + y;
        if (x0 + w > t->w || y0 + h > rows) continue;
        *tx = x0;
        *ty = y0;
        return i;
    }
    return -1;
}

/* A block transfer between targets, drawn on the GPU: what xg_tx says, set by rt_gpu_transfer_begin. */
static struct { int on, src, sx, sy, dst, dx, dy, w, h; } xg_tx;
static int xg_tx_log;  /* the first few transfers that needed a write-back, in the log */

static void xg_gpu_copy(void) {
    xg_sv = xg_vc_ok = 0;
    XgTarget *S = &xg_t[xg_tx.src], *D = &xg_t[xg_tx.dst];
    xg_flush_batch();
    if (!xg_resolve_color(xg_tx.src)) return;
    int keep = xg_bsrc;
    xg_bsrc = xg_tx.src;  /* not parked away while D comes into eDRAM */
    xg_grow(xg_tx.dst, xg_tx.dx + xg_tx.w > D->uw ? xg_tx.dx + xg_tx.w : D->uw,
            xg_tx.dy + xg_tx.h > D->uh ? xg_tx.dy + xg_tx.h : D->uh);
    int ok = xg_make_resident(xg_tx.dst, 0);
    xg_bsrc = keep;
    if (!ok) return;
    xg_pend_flush(xg_tx.dst);
    xg_set_target(xg_tx.dst);
    int x0 = xg_tx.dx, y0 = xg_tx.dy, x1 = x0 + xg_tx.w, y1 = y0 + xg_tx.h;
    float l = 2.0f * (x0 - 0.5f) / D->w - 1.0f, r = 2.0f * (x1 - 0.5f) / D->w - 1.0f;
    float tp = 1.0f - 2.0f * (y0 - 0.5f) / D->h, bt = 1.0f - 2.0f * (y1 - 0.5f) / D->h;
    float u0 = (float)xg_tx.sx / S->w, u1 = (float)(xg_tx.sx + xg_tx.w) / S->w;
    float v0 = (float)xg_tx.sy / S->h, v1 = (float)(xg_tx.sy + xg_tx.h) / S->h;
    const float q[16] = { l, tp, u0, v0,   r, tp, u1, v0,   l, bt, u0, v1,   r, bt, u1, v1 };
    uint32_t off = xg_ring_take(sizeof(q));
    volatile uint32_t *d = xg_ring + off / 4;
    for (int k = 0; k < 16; k++) xg_put(d + k, q[k]);
    xsdk_gpu_invalidate(xg_ring_addr + off, sizeof(q));
    static const XsdkBlend b = { XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD, XSDK_BLEND_ONE, XSDK_BLEND_ZERO,
                                 XSDK_BLEND_OP_ADD, XSDK_WRITE_ALL, false };
    XsdkBlendState bs;
    xsdk_gpu_blend_state(&bs, &b);
    xsdk_gpu_set_blend(&bs);
    XsdkDepthStencil ds;
    memset(&ds, 0, sizeof(ds));
    XsdkDepthStencilState dss;
    xsdk_gpu_depth_stencil_state(&dss, &ds);
    xsdk_gpu_set_depth_stencil(&dss);
    xsdk_gpu_set_scissor((uint32_t)x0, (uint32_t)y0, (uint32_t)xg_tx.w, (uint32_t)xg_tx.h);
    xsdk_gpu_set_shaders(&xg_blit_vs, &xg_blit_ps);
    xsdk_built_shader_set_literals(&blit_vert);
    xsdk_built_shader_set_literals(&blit_frag);
    xsdk_gpu_set_texture(BLIT_FRAG_SAMPLER_0_0, &S->rtex, &xg_point);
    xsdk_gpu_set_vertices(0, xg_ring_addr + off, sizeof(q));
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
    /* eDRAM is newer there; memory has what the CPU copied, which the shadow takes so it isn't seen as a CPU write */
    if (!D->dirty) { D->dx0 = x0; D->dy0 = y0; D->dx1 = x1; D->dy1 = y1; }
    else {
        if (x0 < D->dx0) D->dx0 = x0;
        if (y0 < D->dy0) D->dy0 = y0;
        if (x1 > D->dx1) D->dx1 = x1;
        if (y1 > D->dy1) D->dy1 = y1;
    }
    D->dirty = 1;
    D->gen++;
    D->last = xg_frame;
    S->last = xg_frame;
    xg_shadow_rows(D, y0, y1);
    xg_st.gpu_copies++;
}

void rt_gpu_transfer_begin(uint32_t src, uint32_t spitch, int sx, int sy, uint32_t dst, uint32_t dpitch, int dx, int dy,
                           int w, int h, int bpp, int readback) {
    xg_drain();
    (void)readback;
    xg_tx.on = 0;
    if (!xg_active || w <= 0 || h <= 0) return;
    uint32_t s0, s1, d0, d1;
    xg_span(src, spitch, sx, sy, w, h, bpp, &s0, &s1);
    xg_span(dst, dpitch, dx, dy, w, h, bpp, &d0, &d1);
    /* from a target: copied on the GPU, into a target, made one if the destination isn't in any yet */
    int stx, sty, si = spitch ? xg_find(src, spitch, bpp, sx, sy, w, h, &stx, &sty, 1) : -1;
    if (si >= 0 && (xg_t[si].resident || xg_t[si].parked) && dpitch && dpitch / (uint32_t)bpp <= 512) {
        int dtx, dty, di = xg_find(dst, dpitch, bpp, dx, dy, w, h, &dtx, &dty, 0);
        if (di < 0) {
            int clash = 0;
            for (int i = 0; i < XG_SLOTS; i++)
                if (XG_OVERLAPS(&xg_t[i], dst, dst + 272u * dpitch)) clash = 1;
            if (!clash && dy + h <= 272 && dx + w <= (int)(dpitch / (uint32_t)bpp)) {
                xg_flush_batch();
                int keep = xg_bsrc, ox, oy;
                xg_bsrc = si;  /* not the target given up for the new one */
                di = xg_target_for(dst, dpitch, bpp, xg_t[si].fmt, &ox, &oy);
                xg_bsrc = keep;
                dtx = dx;
                dty = dy;
                xg_st.tx_targets++;
            }
        }
        if (di >= 0 && xg_t[di].fmt == xg_t[si].fmt) {
            xg_tx.on = 1;
            xg_tx.src = si; xg_tx.sx = stx; xg_tx.sy = sty;
            xg_tx.dst = di; xg_tx.dx = dtx; xg_tx.dy = dty;
            xg_tx.w = w; xg_tx.h = h;
            return;
        }
    }
    (void)s0; (void)s1; (void)d0; (void)d1;
    for (int i = 0; i < XG_SLOTS; i++) {
        const XgTarget *t = &xg_t[i];
        if (!t->dirty) continue;
        /* the source only: what the copy writes replaces the GPU's pixels there, and the rest stay newer in eDRAM */
        if (xg_rect_hits(t, src, spitch, sx, sy, w, h, bpp, t->dx0, t->dy0, t->dx1, t->dy1)) {
            xg_st.wb_tx++;
            if (xg_tx_log++ < 24)
                printf("[gpu] transfer write-back: %08X/%u (%d,%d) -> %08X/%u (%d,%d) %dx%d bpp %d; target %08X/%u rows %d\n",
                       src, spitch, sx, sy, dst, dpitch, dx, dy, w, h, bpp, xg_t[i].addr, xg_t[i].pitch, xg_t[i].uh);
            xg_write_back(i);
        }
    }
}

/* memory changed under a target: what is in eDRAM there is drawn again from memory */
static void xg_reload(uint32_t dst, uint32_t dpitch, int dx, int dy, int w, int h, int bpp) {
    if (!xg_active || w <= 0 || h <= 0) return;
    uint32_t d0, d1;
    xg_span(dst, dpitch, dx, dy, w, h, bpp, &d0, &d1);
    for (int i = 0; i < XG_SLOTS; i++) {
        XgTarget *t = &xg_t[i];
        if (!XG_OVERLAPS(t, d0, d1) || !xg_rect_hits(t, dst, dpitch, dx, dy, w, h, bpp, 0, 0, t->uw, t->uh)) continue;
        if (t->parked) {  /* memory is newer: drawn from there next time */
            if (t->dirty) xg_write_back(i);
            t->parked = 0;
            xg_shadow_rows(t, 0, t->h);
            continue;
        }
        if (!t->resident) continue;
        xg_st.load_reload++;
        if (dpitch == t->pitch && bpp == t->bpp && dst >= t->addr) {
            /* just the rectangle, over what eDRAM has: memory has the newest there, eDRAM everywhere else */
            uint32_t off = dst - t->addr;
            int ty = (int)(off / t->pitch) + dy, tx = (int)(off % t->pitch) / bpp + dx;
            xg_pend(i, tx, ty, tx + w, ty + h);
        } else {
            /* another layout (a texture's pitch inside a framebuffer's rows): each of its rows touches part of a
             * target row; those runs, merged by row and then down equal runs, are loaded as rectangles */
            static uint16_t run0[512], run1[512];
            int rows_hit = 0, rmin = t->uh, rmax = -1;
            for (int r = 0; r < t->uh; r++) { run0[r] = 0xFFFF; run1[r] = 0; }
            for (int r = 0; r < h; r++) {
                uint32_t a0 = dst + (uint32_t)(dy + r) * (dpitch ? dpitch : 0) + (uint32_t)(dx * bpp), a1 = a0 + (uint32_t)(w * bpp);
                if (a1 <= t->addr) continue;
                for (uint32_t pa = a0 < t->addr ? t->addr : a0; pa < a1;) {
                    uint32_t off = pa - t->addr;
                    int tr = (int)(off / t->pitch);
                    if (tr >= t->uh) break;
                    uint32_t row0 = t->addr + (uint32_t)tr * t->pitch, rowe = row0 + t->pitch;
                    uint32_t e = a1 < rowe ? a1 : rowe;
                    int c0 = (int)((pa - row0) / (uint32_t)t->bpp), c1 = (int)((e - row0 + (uint32_t)t->bpp - 1) / (uint32_t)t->bpp);
                    if (c1 > t->uw) c1 = t->uw;
                    if (c0 < c1) {
                        if (c0 < run0[tr]) run0[tr] = (uint16_t)c0;
                        if (c1 > run1[tr]) run1[tr] = (uint16_t)c1;
                        if (tr < rmin) rmin = tr;
                        if (tr > rmax) rmax = tr;
                        rows_hit++;
                    }
                    pa = e;
                }
                if (!dpitch) break;
            }
            for (int r = rmin; r <= rmax;) {
                if (run0[r] >= run1[r]) { r++; continue; }
                int r2 = r + 1;
                while (r2 <= rmax && run0[r2] == run0[r] && run1[r2] == run1[r]) r2++;
                xg_pend(i, run0[r], r, run1[r], r2);
                r = r2;
            }
            (void)rows_hit;
        }
    }
}

void rt_gpu_transfer_end(uint32_t dst, uint32_t dpitch, int dx, int dy, int w, int h, int bpp) {
    xg_drain();
    if (xg_tx.on) {
        xg_tx.on = 0;
        xg_gpu_copy();
        return;
    }
    xg_reload(dst, dpitch, dx, dy, w, h, bpp);
}

void rt_gpu_memory_written(uint32_t dst, uint32_t dpitch, int dx, int dy, int w, int h, int bpp) {
    xg_drain();
    xg_reload(dst, dpitch, dx, dy, w, h, bpp);
}

/* End of frame. When the frame shown is a target the GPU drew (and memory doesn't have yet), it is resolved into the
 * target's texture and the host shows that (rt_gpu_xsdk_shown), with no trip through memory: whoever reads that memory
 * later has it written back first (texture_is_target, sync_span, transfers). Anything else the host reads from memory. */
static int xg_shown = -1, xg_shown_oy;

/* --gpu-dump N (RT_GPU_DUMP): at frame N, every target written back and saved as gow360_dump_<frame>_<slot>_<addr>.bmp
 * (beside the .xex, else in cache:), with a line in the log for each. Under Xenia the write-back reads what the GPU
 * drew only with readback_resolve = true in its config. */
static void xg_dump_bmp(const char *name, const XgTarget *t) {
    char path[96];
    snprintf(path, sizeof(path), "%s", name);
    FILE *f = fopen(path, "wb");
    if (!f) { snprintf(path, sizeof(path), "cache:\\%s", name); f = fopen(path, "wb"); }
    if (!f) { printf("[gpu] dump: can't write %s\n", name); return; }
    int w = t->uw > 0 ? t->uw : t->w, h = t->uh > 0 ? t->uh : t->h;
    uint32_t data = (uint32_t)w * (uint32_t)h * 4u, hd[13];
    uint8_t b[54];
    hd[0] = 54u + data; hd[1] = 0; hd[2] = 54; hd[3] = 40; hd[4] = (uint32_t)w; hd[5] = (uint32_t)-h;  /* top-down */
    hd[6] = 1u | 32u << 16; hd[7] = 0; hd[8] = data; hd[9] = 2835; hd[10] = 2835; hd[11] = 0; hd[12] = 0;
    b[0] = 'B'; b[1] = 'M';
    for (int k = 0; k < 13; k++)  /* little-endian, whatever the host */
        for (int j = 0; j < 4; j++) b[2 + k * 4 + j] = (uint8_t)(hd[k] >> (8 * j));
    fwrite(b, 1, 54, f);
    uint8_t *row = (uint8_t *)malloc((size_t)w * 4);
    for (int y = 0; row && y < h; y++) {
        const uint8_t *p = rt_ptr(t->addr + (uint32_t)y * t->pitch);
        for (int x = 0; x < w; x++, p += t->bpp) {
            uint32_t c = xg_from_psp(p, t->fmt);
            row[x * 4] = (uint8_t)c; row[x * 4 + 1] = (uint8_t)(c >> 8); row[x * 4 + 2] = (uint8_t)(c >> 16); row[x * 4 + 3] = 0xFF;
        }
        fwrite(row, 1, (size_t)w * 4, f);
    }
    free(row);
    fclose(f);
    printf("[gpu] dump: %s\n", path);
}

static void xg_dump(uint32_t shown_addr) {
    static long at = -2;
    if (at == -2) { const char *e = getenv("RT_GPU_DUMP"); at = e ? atol(e) : -1; }
    if (at < 0 || (long)xg_frame != at) return;
    printf("[gpu] dump at frame %ld: the PSP shows %08X\n", at, shown_addr);
    for (int i = 0; i < XG_SLOTS; i++) {
        XgTarget *t = &xg_t[i];
        if (!t->used) continue;
        printf("[gpu] dump: slot %d addr %08X pitch %u bpp %d fmt %d size %dx%d drawn %dx%d tile %d+%d resident %d parked %d "
               "dirty %d [%d,%d)-[%d,%d) last frame %llu\n", i, t->addr, t->pitch, t->bpp, t->fmt, t->w, t->h, t->uw, t->uh,
               t->tile, t->tiles, t->resident, t->parked, t->dirty, t->dx0, t->dy0, t->dx1, t->dy1, (unsigned long long)t->last);
        xg_write_back(i);
        char name[64];
        snprintf(name, sizeof(name), "gow360_dump_%ld_%d_%08X.bmp", at, i, t->addr);
        xg_dump_bmp(name, t);
    }
    fflush(stdout);
}

void rt_gpu_present(uint32_t addr, uint32_t stride, uint32_t fmt) {
    xg_drain();
    if (!xg_active) return;
    xg_flush_batch();
    xg_dump(addr);
    xg_shown = -1;
    int bpp = fmt == 3 ? 4 : 2;
    uint32_t pitch = stride * (uint32_t)bpp;
    for (int i = 0; addr && stride && i < XG_SLOTS; i++) {
        XgTarget *t = &xg_t[i];
        if (!t->used || (!t->resident && !t->parked) || t->pitch != pitch || t->bpp != bpp || addr < t->addr) continue;
        uint32_t off = addr - t->addr;
        if (off % pitch || (int)(off / pitch) + 272 > t->h) continue;
        xg_check_cpu(i);  /* a frame the CPU drew into */
        if (!t->dirty) break;  /* memory has it all: the host reads it from there */
        static int show_mem = -1;  /* --gpu-show-memory: the frame back into memory, shown from there (diagnosis) */
        if (show_mem < 0) {
            const char *e = getenv("RT_GPU_SHOW_MEM");
            show_mem = e && atoi(e) != 0;
            if (show_mem) printf("[gpu] frames written back to memory and shown from there\n");
        }
        if (show_mem) { xg_write_back(i); break; }
        if (!xg_resolve_color(i)) break;
        xg_shown = i;
        xg_shown_oy = (int)(off / pitch);
        break;
    }
    xg_cur = -1;  /* the host's pass resolves next, which undoes any target: set ours again at the next draw */
    xg_sv = xg_vc_ok = 0;  /* and draws with its own shaders */
    xg_frame++;
    xg_evict_textures();
}

/* The frame rt_gpu_present resolved, for the host to show: the texture, and the PSP screen's corner texture
 * coordinates in it (u0, v0, u1, v1); NULL to read the frame from memory. */
const XsdkTexture *rt_gpu_xsdk_shown(float uv[4]) {
    xg_drain();
    if (!xg_active || xg_shown < 0) return NULL;
    const XgTarget *t = &xg_t[xg_shown];
    uv[0] = 0.0f;
    uv[1] = (float)xg_shown_oy / (float)t->h;
    uv[2] = 480.0f / (float)t->w;
    uv[3] = (float)(xg_shown_oy + 272) / (float)t->h;
    return &t->rtex;
}

int rt_gpu_read_target(uint32_t addr, uint32_t stride, uint32_t fmt, uint8_t *rgba) {
    xg_drain();
    (void)addr; (void)stride; (void)fmt; (void)rgba;
    return 0;  /* frames are read from memory, which rt_gpu_present keeps up to date */
}
uint8_t *rt_gpu_read_target_full(uint32_t addr, uint32_t stride, uint32_t fmt, int *w, int *h) {
    xg_drain();
    (void)addr; (void)stride; (void)fmt; (void)w; (void)h;
    return NULL;
}
void rt_gpu_debug_compare_texture(uint32_t addr, uint32_t pitch, int bpp, int fmt, int w, int h) {
    (void)addr; (void)pitch; (void)bpp; (void)fmt; (void)w; (void)h;
}

void rt_gpu_report(void) {
    xg_drain();
    if (!xg_active) return;
    static uint64_t last_load, last_wb, last_wait, last_draw, last_timed;
    uint64_t fr = rt_prof_frames - last_timed ? rt_prof_frames - last_timed : 1;  /* timings: the frames timed */
    last_timed = rt_prof_frames;
    printf("[gpu] ms per frame: %.2f in rt_gpu_draw (loads, write-backs inside), %.2f loads, %.2f write-backs, "
           "%.2f waiting for staging\n",
           (xg_st.us_draw - last_draw) / 1000.0 / fr, (xg_st.us_load - last_load) / 1000.0 / fr,
           (xg_st.us_wb - last_wb) / 1000.0 / fr, (xg_st.us_wait - last_wait) / 1000.0 / fr);
    {
        static uint64_t q0, d0, w0, wu0, f0;
        double cf = (double)(xg_frame - xq_f0 ? xg_frame - xq_f0 : 1);
        if (xq_on)
            printf("[gpu] renderer thread: %.0f T&L draws queued a frame; the GE waited for it %.2f ms a frame, at %.0f of %.0f "
                   "drains, %.0f times for room\n", (xq_queued - q0) / cf, (xq_wait_us - wu0) / 1000.0 / cf,
                   (xq_waited - w0) / cf, (xq_drains - d0) / cf, (xq_full - f0) / cf);
        q0 = xq_queued; d0 = xq_drains; w0 = xq_waited; wu0 = xq_wait_us; f0 = xq_full; xq_f0 = xg_frame;
    }
    printf("[gpu] write-backs for: %llu transfers, %llu textures, %llu CPU reads, %llu reloads, %llu CPU writes, %llu targets\n",
           (unsigned long long)xg_st.wb_tx, (unsigned long long)xg_st.wb_tex, (unsigned long long)xg_st.wb_sync,
           (unsigned long long)xg_st.wb_reload, (unsigned long long)xg_st.wb_cpu, (unsigned long long)xg_st.wb_target);
    last_load = xg_st.us_load; last_wb = xg_st.us_wb; last_wait = xg_st.us_wait; last_draw = xg_st.us_draw;
    printf("[gpu] loads: %llu new, %llu format changes, %llu memory changes, %.1f Mpixels; %llu parked, %llu restored, "
           "%llu new targets, %llu staging waits; %llu transfers on the GPU (%llu into new targets)\n",
           (unsigned long long)xg_st.load_new, (unsigned long long)xg_st.load_fmt, (unsigned long long)xg_st.load_reload,
           xg_st.load_px / 1e6, (unsigned long long)xg_st.parks, (unsigned long long)xg_st.restores,
           (unsigned long long)xg_st.new_targets, (unsigned long long)xg_st.stage_waits,
           (unsigned long long)xg_st.gpu_copies, (unsigned long long)xg_st.tx_targets);
    printf("[gpu] memory-change loads dropped (inside one waiting to load): %llu\n", (unsigned long long)xg_st.pend_dropped);
    printf("[gpu] hardware T&L: %llu draws in %llu GPU draws, %llu triangles; state set %llu times, kept %llu; %llu "
           "constant registers sent; vertex memory %u of %u KB\n", (unsigned long long)xg_st.tl_draws,
           (unsigned long long)xg_st.tl_batches, (unsigned long long)xg_st.tl_tris, (unsigned long long)xg_st.state_sets,
           (unsigned long long)xg_st.state_kept, (unsigned long long)xg_st.vc_regs, xg_arena_used >> 10, XG_ARENA_BYTES >> 10);
    printf("[gpu] Xenos: %llu draws in %llu batches, %llu vertices; %llu write-backs, %llu loads, %llu textures uploaded, "
           "%llu target switches, %llu frames; %llu batches sampling targets, %llu CPU writes merged, %llu logic-op batches\n",
           (unsigned long long)xg_st.draws, (unsigned long long)xg_st.batches, (unsigned long long)xg_st.verts,
           (unsigned long long)xg_st.writebacks, (unsigned long long)xg_st.loads, (unsigned long long)xg_st.tex_uploads,
           (unsigned long long)xg_st.target_switches, (unsigned long long)xg_frame, (unsigned long long)xg_st.rtt,
           (unsigned long long)xg_st.cpu_writes, (unsigned long long)xg_st.logic);
}

/* ---- start and end ------------------------------------------------------------------------------------ */

static int xg_load_shader(XsdkShader *s, const XsdkBuiltShader *b, const char *name) {
    NTSTATUS st = xsdk_shader_load(s, b->container, b->container_bytes);
    if (!NT_SUCCESS(st)) { fprintf(stderr, "[gpu] shader %s: 0x%08X\n", name, (unsigned)st); return 0; }
    return 1;
}

/* The GPU is opened by the host (rt_host_xsdk.inc) before this. */
int rt_gpu_init(void *window, const char *driver) {
    (void)window; (void)driver;
    if (!xg_load_shader(&xg_ge_vs, &ge_vert, "ge.vert") || !xg_load_shader(&xg_ge_ps, &ge_frag, "ge.frag") ||
        !xg_load_shader(&xg_blit_vs, &blit_vert, "blit.vert") || !xg_load_shader(&xg_blit_ps, &blit_frag, "blit.frag") ||
        !xg_load_shader(&xg_sten_ps, &stencil_frag, "stencil.frag") || !xg_load_shader(&xg_rest_ps, &restore_frag, "restore.frag"))
        return 0;
    static const XsdkVertexElement ge_layout[] = {
        { .usage = XSDK_USAGE_POSITION, .usage_index = 0, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 0 },
        { .usage = XSDK_USAGE_COLOR, .usage_index = 0, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 16 },
        { .usage = XSDK_USAGE_TEXCOORD, .usage_index = 0, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 32 },
        { .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 48 },
    };
    static const uint32_t ge_stride[1] = { XG_VTX_FLOATS * 4 };
    static const XsdkVertexElement blit_layout[] = {
        { .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
        { .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8 },
    };
    static const uint32_t blit_stride[1] = { 16 };
    NTSTATUS st = xsdk_shader_set_vertex_layout(&xg_ge_vs, ge_layout, 4, ge_stride);
    /* hardware T&L: position, colour, uv, normal, two groups of weights (GPU_TL_FLOATS) */
    if (xg_load_shader(&xg_tl_vs, &ge_tl_vert, "ge_tl.vert")) {
        static const XsdkVertexElement tl_layout[] = {
            { .usage = XSDK_USAGE_POSITION, .usage_index = 0, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 0 },
            { .usage = XSDK_USAGE_COLOR, .usage_index = 0, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 16 },
            { .usage = XSDK_USAGE_TEXCOORD, .usage_index = 0, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 32 },
            { .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 48 },
            { .usage = XSDK_USAGE_TEXCOORD, .usage_index = 2, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 64 },
            { .usage = XSDK_USAGE_TEXCOORD, .usage_index = 3, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 80 },
        };
        static const uint32_t tl_stride[1] = { GPU_TL_FLOATS * 4 };
        xg_tl_ok = NT_SUCCESS(xsdk_shader_set_vertex_layout(&xg_tl_vs, tl_layout, 6, tl_stride));
        const char *e = getenv("RT_TL");
        if (e && atoi(e) == 0) xg_tl_ok = 0;
    }
    {
        XsdkRaster r;
        memset(&r, 0, sizeof(r));
        r.fill = XSDK_FILL_SOLID;
        r.cull = XSDK_CULL_NONE;
        xsdk_gpu_raster_state(&xg_raster[0], &r);
        /* culling the back faces, front ones counter-clockwise: the clockwise ones go (on screen, docs/HARDWARE.md) */
        r.cull = XSDK_CULL_BACK;
        r.front_clockwise = false;
        xsdk_gpu_raster_state(&xg_raster[1], &r);
        r.front_clockwise = true;
        xsdk_gpu_raster_state(&xg_raster[2], &r);
    }
    if (NT_SUCCESS(st)) st = xsdk_shader_set_vertex_layout(&xg_blit_vs, blit_layout, 2, blit_stride);
    if (!NT_SUCCESS(st)) { fprintf(stderr, "[gpu] vertex layout: 0x%08X\n", (unsigned)st); return 0; }
    xg_ring = (volatile uint32_t *)xsdk_gpu_alloc(XG_RING_BYTES);
    xg_cpu = (uint32_t *)malloc((size_t)XG_STAGE_W * XG_STAGE_H * 4 * 2);  /* colour and stencil rows */
    xg_tex = (XgTex *)calloc(XG_TEX_SLOTS, sizeof(XgTex));
    if (!xg_ring || !xg_cpu || !xg_tex) { fprintf(stderr, "[gpu] out of memory\n"); return 0; }
    xg_ring_addr = xsdk_gpu_address(xg_ring);
    xg_arena = (uint8_t *)xsdk_gpu_alloc(XG_ARENA_BYTES);
    if (xg_arena) xg_arena_addr = xsdk_gpu_address((volatile uint32_t *)xg_arena);
    else xg_tl_ok = 0;
    for (int i = 0; i < XG_STAGES; i++)
        if (!NT_SUCCESS(xsdk_texture_create(&xg_stages[i], XSDK_FORMAT_A8R8G8B8, XG_STAGE_W, XG_STAGE_H, 1, false))) {
            fprintf(stderr, "[gpu] no memory for the staging textures\n");
            return 0;
        }
    if (!NT_SUCCESS(xsdk_texture_create(&xg_white, XSDK_FORMAT_A8R8G8B8, 32, 32, 1, false))) return 0;
    for (int i = 0; i < 32 * 32; i++) xg_cpu[i] = 0xFFFFFFFFu;
    xsdk_texture_upload(&xg_white, 0, xg_cpu, 32 * 4);
    xsdk_gpu_invalidate(xg_white.address, xg_white.size_bytes);
    XsdkSampler s;
    memset(&s, 0, sizeof(s));
    s.mag_filter = s.min_filter = s.mip_filter = XSDK_FILTER_POINT;
    s.address_u = s.address_v = s.address_w = XSDK_ADDRESS_CLAMP;
    xsdk_texture_sampler_state(&xg_point, &s);
    xsdk_gpu_set_resolve_clears(false, false);  /* write-backs leave eDRAM as it is */
    xg_tile0 = xsdk_gpu_target_tiles(1280, 720);  /* the display's colour, depth on the same tiles */
    xg_active = 1;
    xq_start();
    printf("[gpu] Xenos renderer: %d targets in %u eDRAM tiles (the rest parked), %u MB vertex ring; hardware T&L %s\n",
           XG_SLOTS, XSDK_EDRAM_TILES - xg_tile0, XG_RING_BYTES >> 20, xg_tl_ok ? "on" : "off");
    return 1;
}

void rt_gpu_shutdown(void) {
    xg_drain();
    if (xq_on) {
        xq_quit = 1;
        while (!xq_gone) xq_cpu_relax();
        xq_on = 0;
    }
    if (!xg_active) return;
    xg_flush_batch();
    xsdk_gpu_wait(xsdk_gpu_fence(), XG_WAIT_MS);
    for (int i = 0; i < XG_SLOTS; i++) xg_free_target(&xg_t[i]);
    for (int i = 0; i < XG_TEX_SLOTS; i++)
        if (xg_tex[i].key) xsdk_texture_free(&xg_tex[i].tex);
    for (int i = 0; i < XG_STAGES; i++) xsdk_texture_free(&xg_stages[i]);
    xsdk_texture_free(&xg_white);
    xsdk_gpu_free(xg_ring);
    if (xg_arena) xsdk_gpu_free((volatile uint32_t *)xg_arena);
    xsdk_shader_free(&xg_ge_vs);
    xsdk_shader_free(&xg_ge_ps);
    xsdk_shader_free(&xg_blit_vs);
    xsdk_shader_free(&xg_blit_ps);
    xsdk_shader_free(&xg_sten_ps);
    xsdk_shader_free(&xg_rest_ps);
    if (xg_tl_ok) xsdk_shader_free(&xg_tl_vs);
    free(xg_cpu);
    free(xg_tex);
    xg_active = 0;
}

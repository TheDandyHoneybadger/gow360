/* PSP GE display-list interpreter (control flow, state, matrices, CLUT) plus statistics.
 * Command semantics follow PPSSPP (GPU/GPUCommon.cpp, GPU/ge_constants.h, v1.20.4).
 * Drawing is done by rt_gesoft.c. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "rt_ge_internal.h"
#include "rt_frames.h"

Ge ge;
GeStats ge_stats;
int rt_ge_skip_draw;
int ge_setup_dirty = GE_DIRTY_ALL;

/* Commands that never change what ge_draw_prim derives per draw: control flow, addresses, and
 * state the renderer reads per vertex or per use (bones, morph weights, texgen matrix,
 * transfers, CLUT loads). Any other command that writes a new value marks the setup dirty. */
static uint8_t g_setup_neutral[256], g_raster_only[256];
static void init_setup_neutral(void) {
    static const uint8_t cmds[] = {
        GE_CMD_NOP, GE_CMD_VADDR, GE_CMD_IADDR, GE_CMD_PRIM, GE_CMD_BEZIER, GE_CMD_SPLINE, GE_CMD_BOUNDINGBOX,
        GE_CMD_JUMP, GE_CMD_BJUMP, GE_CMD_CALL, GE_CMD_RET, GE_CMD_END, GE_CMD_SIGNAL, GE_CMD_FINISH, GE_CMD_BASE,
        GE_CMD_OFFSETADDR, GE_CMD_ORIGIN, GE_CMD_BONEMATRIXNUMBER, GE_CMD_BONEMATRIXDATA, GE_CMD_TGENMATRIXNUMBER,
        GE_CMD_TGENMATRIXDATA, GE_CMD_WORLDMATRIXNUMBER, GE_CMD_VIEWMATRIXNUMBER, GE_CMD_PROJMATRIXNUMBER,
        GE_CMD_CLUTADDR, GE_CMD_CLUTADDRUPPER, GE_CMD_LOADCLUT, GE_CMD_TRANSFERSRC, GE_CMD_TRANSFERSRCW,
        GE_CMD_TRANSFERDST, GE_CMD_TRANSFERDSTW, GE_CMD_TRANSFERSTART, GE_CMD_TRANSFERSRCPOS, GE_CMD_TRANSFERDSTPOS,
        GE_CMD_TRANSFERSIZE, GE_CMD_TEXFLUSH, GE_CMD_TEXSYNC,
    };
    for (size_t i = 0; i < sizeof(cmds); i++) g_setup_neutral[cmds[i]] = 1;
    for (int i = 0; i < 8; i++) g_setup_neutral[GE_CMD_MORPHWEIGHT0 + i] = 1;
    /* state setup_raster reads and setup_transform doesn't (nor the T&L constants): textures, blending, tests,
     * buffers. A change marks the raster setup alone dirty (GE_DIRTY_RASTER). */
    static const uint8_t raster[] = {
        GE_CMD_TEXFORMAT, GE_CMD_TEXMODE, GE_CMD_CLUTFORMAT, GE_CMD_TEXFILTER, GE_CMD_TEXWRAP, GE_CMD_TEXLEVEL,
        GE_CMD_TEXFUNC, GE_CMD_TEXENVCOLOR, GE_CMD_TEXLODSLOPE, GE_CMD_ALPHABLENDENABLE, GE_CMD_BLENDMODE,
        GE_CMD_BLENDFIXEDA, GE_CMD_BLENDFIXEDB, GE_CMD_ALPHATESTENABLE, GE_CMD_ALPHATEST, GE_CMD_ZTESTENABLE,
        GE_CMD_ZTEST, GE_CMD_STENCILTESTENABLE, GE_CMD_STENCILTEST, GE_CMD_STENCILOP, GE_CMD_ZWRITEDISABLE,
        GE_CMD_MASKRGB, GE_CMD_MASKALPHA, GE_CMD_COLORTESTENABLE, GE_CMD_COLORTEST, GE_CMD_COLORREF,
        GE_CMD_COLORTESTMASK, GE_CMD_LOGICOPENABLE, GE_CMD_LOGICOP, GE_CMD_DITHERENABLE, GE_CMD_FOGCOLOR,
        GE_CMD_SCISSOR1, GE_CMD_SCISSOR2, GE_CMD_MINZ, GE_CMD_MAXZ, GE_CMD_FRAMEBUFWIDTH, GE_CMD_FRAMEBUFPIXFORMAT,
        GE_CMD_ZBUFPTR, GE_CMD_ZBUFWIDTH, GE_CMD_ANTIALIASENABLE, GE_CMD_CULLFACEENABLE, GE_CMD_CULL,
    };
    for (size_t i = 0; i < sizeof(raster); i++) g_raster_only[raster[i]] = 1;
    for (int i = 0; i < 8; i++) {
        g_raster_only[GE_CMD_TEXADDR0 + i] = 1;
        g_raster_only[GE_CMD_TEXBUFWIDTH0 + i] = 1;
        g_raster_only[GE_CMD_TEXSIZE0 + i] = 1;
    }
}

static uint32_t f_bits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
static float ge_float(uint32_t op) { uint32_t b = op << 8; float f; memcpy(&f, &b, 4); return f; }

uint32_t ge_rel(uint32_t data) {
    uint32_t ext = ((ge.cmd[GE_CMD_BASE] & 0x000F0000u) << 8) | data;
    return (ge.offset + ext) & 0x0FFFFFFFu;
}

static void count_u32(GeCount *t, int n, uint32_t key) {
    for (int i = 0; i < n; i++) {
        if (t[i].count && t[i].key == key) { t[i].count++; return; }
        if (!t[i].count) { t[i].key = key; t[i].count = 1; return; }
    }
}

/* the per-draw tables of the end-of-run report (vertex types, texture formats, blend modes, framebuffers): four
 * searches a draw, off on the console unless RT_GE_STATS=1 */
static int g_ge_tables = -1;
static void note_prim(uint32_t op) {
    uint32_t vt = ge.cmd[GE_CMD_VERTEXTYPE] & 0xFFFFFF, prim = (op >> 16) & 7;
    ge_stats.prims++;
    ge_stats.prim_type[prim]++;
    ge_stats.vertices += op & 0xFFFF;
    if (g_ge_tables < 0) {
        const char *e = getenv("RT_GE_STATS");
#if defined(__XSDK__)
        g_ge_tables = e && atoi(e) != 0;
#else
        g_ge_tables = !(e && atoi(e) == 0);
#endif
    }
    if (!g_ge_tables) return;
    count_u32(ge_stats.vtypes, GE_STAT_SLOTS, vt);
    if (vt & (1u << 23)) ge_stats.through++;
    if (ge.cmd[GE_CMD_CLEARMODE] & 1) ge_stats.clears++;
    if (ge.cmd[GE_CMD_LIGHTINGENABLE] & 1 && !(vt & (1u << 23))) ge_stats.lit++;
    if ((vt >> 9) & 3) ge_stats.skinned++;
    if (((vt >> 18) & 7) > 0) ge_stats.morphed++;
    if (ge.cmd[GE_CMD_TEXTUREMAPENABLE] & 1) {
        uint32_t tf = ge.cmd[GE_CMD_TEXFORMAT] & 0xF, sw = ge.cmd[GE_CMD_TEXMODE] & 1;
        count_u32(ge_stats.texfmts, GE_STAT_SLOTS, tf | (sw << 8) | ((ge.cmd[GE_CMD_CLUTFORMAT] & 3) << 12));
    }
    if (ge.cmd[GE_CMD_ALPHABLENDENABLE] & 1) count_u32(ge_stats.blends, GE_STAT_SLOTS, ge.cmd[GE_CMD_BLENDMODE] & 0xFFFFFF);
    count_u32(ge_stats.fbfmts, GE_STAT_SLOTS, (ge.cmd[GE_CMD_FRAMEBUFPIXFORMAT] & 3) | ((ge.cmd[GE_CMD_FRAMEBUFPTR] & 0x1FFFF0) << 4));
}

static void load_clut(uint32_t op) {
    uint32_t addr = ((ge.cmd[GE_CMD_CLUTADDRUPPER] & 0x0F0000) << 8) | (ge.cmd[GE_CMD_CLUTADDR] & 0xFFFFF0);
    uint32_t bytes = (op & 0x3F) * 32;
    if (bytes > sizeof(ge.clut)) bytes = sizeof(ge.clut);
    ge_sync_read(addr, bytes, FLUSH_CLUT);  /* the palette may be drawing still queued */
    memcpy(ge.clut, rt_ptr(addr), bytes);
    ge_clut_changed();
}

static struct { uint32_t pc, op, to; } g_hist[64];
static unsigned g_nhist;
static void hist(uint32_t pc, uint32_t op, uint32_t to) { unsigned i = g_nhist++ & 63; g_hist[i].pc = pc; g_hist[i].op = op; g_hist[i].to = to; }

uint32_t ge_list_base, ge_prim_pc;
static void run_list(uint32_t list, uint32_t stall) {
    uint32_t pc = list & 0x0FFFFFFFu, stack[32], stack_off[32], prev = 0;
    ge_list_base = pc;
    g_nhist = 0;
    int sp = 0;
    stall &= 0x0FFFFFFFu;
    ge.offset = 0;
    ge_stats.lists++;
    if (!g_setup_neutral[GE_CMD_NOP]) init_setup_neutral();
    ge_setup_dirty = GE_DIRTY_ALL;
    for (uint32_t steps = 0; steps < 4000000; steps++) {
        if (stall && pc == stall) { ge_stats.stalls++; return; }
        uint32_t op = rt_r32(pc), cmd = op >> 24, data = op & 0xFFFFFF;
        ge_stats.cmds[cmd]++;
        switch (cmd) {
        case GE_CMD_JUMP: hist(pc, op, ge_rel(data & 0xFFFFFC)); pc = ge_rel(data & 0xFFFFFC); prev = op; continue;
        case GE_CMD_BJUMP: if (ge.bbox_false) { pc = ge_rel(data & 0xFFFFFC); prev = op; continue; } break;
        case GE_CMD_CALL:
            if (sp < 32) { stack[sp] = pc + 4; stack_off[sp] = ge.offset; sp++; }
            hist(pc, op, ge_rel(data & 0xFFFFFC));
            pc = ge_rel(data & 0xFFFFFC);
            prev = op;
            continue;
        case GE_CMD_RET:
            if (sp > 0) { sp--; ge.offset = stack_off[sp]; hist(pc, op, stack[sp]); pc = stack[sp] & 0x0FFFFFFFu; prev = op; continue; }
            break;
        case GE_CMD_END:
            if ((prev >> 24) == GE_CMD_SIGNAL) ge_stats.signals++;
            return;  /* FINISH+END (or a bare END) completes the list */
        case GE_CMD_ORIGIN: ge.offset = pc; hist(pc, op, pc); break;
        case GE_CMD_OFFSETADDR: ge.offset = data << 8; hist(pc, op, ge.offset); break;
        case GE_CMD_VADDR: ge.vaddr = ge_rel(data); break;
        case GE_CMD_IADDR: ge.iaddr = ge_rel(data); break;
        case GE_CMD_PRIM: note_prim(op); ge_prim_pc = pc; ge_draw_prim(op); break;
        case GE_CMD_BEZIER: case GE_CMD_SPLINE: ge_stats.patches++; break;
        case GE_CMD_BOUNDINGBOX: ge.bbox_false = ge_bbox(op) == 0; break;
        case GE_CMD_LOADCLUT: load_clut(op); break;
        case GE_CMD_TRANSFERSTART: ge_stats.transfers++; ge_block_transfer(op); break;
        case GE_CMD_WORLDMATRIXNUMBER: ge.world_n = data & 0xF; break;
        /* a matrix element marks the setup dirty only when its value changes: games send each object's whole
         * matrix again before its draws, mostly the same as the last one's (and 11 000 draws a frame in play) */
        case GE_CMD_WORLDMATRIXDATA:
            if (ge.world_n < 12) { if (f_bits(ge.world[ge.world_n]) != op << 8) ge_setup_dirty = GE_DIRTY_ALL; ge.world[ge.world_n++] = ge_float(op); }
            ge.cmd[cmd] = op; prev = op; pc += 4; continue;
        case GE_CMD_VIEWMATRIXNUMBER: ge.view_n = data & 0xF; break;
        case GE_CMD_VIEWMATRIXDATA:
            if (ge.view_n < 12) { if (f_bits(ge.view[ge.view_n]) != op << 8) ge_setup_dirty = GE_DIRTY_ALL; ge.view[ge.view_n++] = ge_float(op); }
            ge.cmd[cmd] = op; prev = op; pc += 4; continue;
        case GE_CMD_PROJMATRIXNUMBER: ge.proj_n = data & 0xF; break;
        case GE_CMD_PROJMATRIXDATA:
            if (ge.proj_n < 16) { if (f_bits(ge.proj[ge.proj_n]) != op << 8) ge_setup_dirty = GE_DIRTY_ALL; ge.proj[ge.proj_n++] = ge_float(op); }
            ge.cmd[cmd] = op; prev = op; pc += 4; continue;
        case GE_CMD_TGENMATRIXNUMBER: ge.tgen_n = data & 0xF; break;
        case GE_CMD_TGENMATRIXDATA: if (ge.tgen_n < 12) ge.tgen[ge.tgen_n++] = ge_float(op); break;
        case GE_CMD_BONEMATRIXNUMBER: ge.bone_n = data & 0x7F; break;
        case GE_CMD_BONEMATRIXDATA: if (ge.bone_n < 96) ge.bone[ge.bone_n++] = ge_float(op); break;
        default:
            if (cmd >= GE_CMD_MORPHWEIGHT0 && cmd <= GE_CMD_MORPHWEIGHT0 + 7) ge.morph[cmd - GE_CMD_MORPHWEIGHT0] = ge_float(op);
            break;
        }
        if (!g_setup_neutral[cmd] && op != ge.cmd[cmd]) ge_setup_dirty |= g_raster_only[cmd] ? GE_DIRTY_RASTER : GE_DIRTY_ALL;
        ge.cmd[cmd] = op;
        prev = op;
        pc += 4;
    }
    if (ge_stats.runaway++ == 0) {  /* describe the first runaway list once */
        printf("[ge] list %08X did not end; trace from start:\n", list);
        uint32_t p = list & 0x0FFFFFFFu;
        for (int i = 0; i < 24; i++, p += 4) printf("  %08X: %08X\n", p, rt_r32(p));
        printf("  ... ended scanning at pc %08X (op %08X); last control-flow events:\n", pc, rt_r32(pc));
        for (unsigned i = g_nhist > 20 ? g_nhist - 20 : 0; i < g_nhist; i++)
            printf("    at %08X op %08X -> %08X\n", g_hist[i & 63].pc, g_hist[i & 63].op, g_hist[i & 63].to);
    }
}

/* Lists run to completion when enqueued; queued drawing is finished before returning. */
uint64_t rt_ge_total_us;  /* display lists run, all along (rt_host_xsdk.inc reports it) */

void rt_ge_run(uint32_t list, uint32_t stall) {
    uint64_t t0 = rt_frames_host_us();
    run_list(list, stall);
    ge_flush(FLUSH_LIST_END);
    uint64_t dt = rt_frames_host_us() - t0;
    rt_perf_us[RT_PERF_GE] += dt;
    rt_ge_total_us += dt;
}

/* ---- the GE on its own thread (rt_ge.h) ---------------------------------------------------------------- */
uint64_t rt_ge_wait_us;
int rt_ge_async;
static volatile int g_ge_closed;
static uint32_t g_ge_submitted;  /* the last list id given (the caller's thread) */

int rt_ge_closed(void) { return g_ge_closed; }

#if defined(__XSDK__)
#include <pthread.h>
#include <stdlib.h>
#include "xsdk/thread.h"

#define GEQ 64
typedef struct {
    int present;
    uint32_t id, list, stall, addr, stride, format;
    uint64_t frame, now;
    RtGePresentFn fn;
} GeItem;
static GeItem g_q[GEQ];
static uint32_t g_qin, g_qout;              /* items given, items done */
static volatile uint32_t g_ge_done;          /* the last list id run */
static uint32_t g_flip_in, g_flip_done;      /* flips given, flips done */
static pthread_mutex_t g_gm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_gwork = PTHREAD_COND_INITIALIZER, g_gdone = PTHREAD_COND_INITIALIZER;
static int g_ge_started;

static uint32_t g_game_hw;  /* the hardware thread the game's thread was on */
static void *ge_thread(void *arg) {
    (void)arg;
    /* a core of its own: the Xenon's two hardware threads on a core share its one in-order pipeline, and the game
     * runs on core 0 (hardware threads 0 and 1). RT_GE_HWTHREAD picks another (0-5). */
    const char *e = getenv("RT_GE_HWTHREAD");
    int hw = e ? atoi(e) : 2;
    uint32_t was = xsdk_thread_hardware_thread();
    if (hw >= 0 && hw < 6 && NT_SUCCESS(xsdk_thread_move((uint32_t)hw)))
        printf("[ge] thread on hardware thread %u (was %u; the game's is %u)\n", xsdk_thread_hardware_thread(), was, g_game_hw);
    else
        printf("[ge] thread stays on hardware thread %u\n", was);
    for (;;) {
        pthread_mutex_lock(&g_gm);
        while (g_qout == g_qin) pthread_cond_wait(&g_gwork, &g_gm);
        GeItem it = g_q[g_qout % GEQ];
        pthread_mutex_unlock(&g_gm);
        if (it.present) {
            if (it.fn(it.frame, it.now, it.addr, it.stride, it.format)) g_ge_closed = 1;
        } else {
            rt_ge_run(it.list, it.stall);
        }
        pthread_mutex_lock(&g_gm);
        g_qout++;
        if (it.present) g_flip_done++;
        else g_ge_done = it.id;
        pthread_cond_broadcast(&g_gdone);
        pthread_mutex_unlock(&g_gm);
    }
    return NULL;
}

static int ge_async_on(void) {
    if (!g_ge_started) {
        g_ge_started = 1;
        g_game_hw = xsdk_thread_hardware_thread();
        const char *e = getenv("RT_GE_ASYNC");
        rt_ge_async = !(e && atoi(e) == 0);
        if (rt_ge_async) {
            pthread_attr_t at;
            pthread_attr_init(&at);
            pthread_attr_setstacksize(&at, 1u << 20);
            pthread_t t;
            if (pthread_create(&t, &at, ge_thread, NULL)) rt_ge_async = 0;
            else pthread_detach(t);
            pthread_attr_destroy(&at);
        }
        printf("[ge] display lists %s\n", rt_ge_async ? "on their own hardware thread (beside the game's)" : "on the game's thread");
    }
    return rt_ge_async;
}

/* waits, timed, with the lock held, until done() */
#define GE_WAIT_UNTIL(cond) do {                                                    \
        uint64_t w0_ = rt_frames_host_us();                                        \
        while (!(cond)) pthread_cond_wait(&g_gdone, &g_gm);                        \
        rt_ge_wait_us += rt_frames_host_us() - w0_;                                \
    } while (0)

static void ge_push(const GeItem *it) {
    pthread_mutex_lock(&g_gm);
    GE_WAIT_UNTIL(g_qin - g_qout < GEQ);
    g_q[g_qin % GEQ] = *it;
    g_qin++;
    pthread_cond_signal(&g_gwork);
    pthread_mutex_unlock(&g_gm);
}

void rt_ge_wait_idle(void) {
    if (!g_ge_started || !rt_ge_async) return;
    pthread_mutex_lock(&g_gm);
    GE_WAIT_UNTIL(g_qout == g_qin);
    pthread_mutex_unlock(&g_gm);
}

/* an id never given counts as the last one given */
static uint32_t ge_clamp(uint32_t id) { return (int32_t)(id - g_ge_submitted) > 0 ? g_ge_submitted : id; }

void rt_ge_wait_list(uint32_t id) {
    if (!g_ge_started || !rt_ge_async) return;
    id = ge_clamp(id);
    pthread_mutex_lock(&g_gm);
    GE_WAIT_UNTIL((int32_t)(g_ge_done - id) >= 0);
    pthread_mutex_unlock(&g_gm);
}

int rt_ge_list_done(uint32_t id) {
    if (!g_ge_started || !rt_ge_async) return 1;
    return (int32_t)(g_ge_done - ge_clamp(id)) >= 0;
}

void rt_ge_submit_list(uint32_t id, uint32_t list, uint32_t stall) {
    g_ge_submitted = id;
    if (!ge_async_on() || stall) {
        rt_ge_wait_idle();
        rt_ge_run(list, stall);
        if (rt_ge_async) {
            pthread_mutex_lock(&g_gm);
            g_ge_done = id;
            pthread_mutex_unlock(&g_gm);
        }
        return;
    }
    GeItem it;
    memset(&it, 0, sizeof(it));
    it.id = id;
    it.list = list;
    it.stall = stall;
    ge_push(&it);
}

void rt_ge_submit_present(RtGePresentFn present, uint64_t frame, uint64_t now_us, uint32_t addr, uint32_t stride,
                          uint32_t format) {
    if (!ge_async_on()) {
        if (present(frame, now_us, addr, stride, format)) g_ge_closed = 1;
        return;
    }
    pthread_mutex_lock(&g_gm);
    GE_WAIT_UNTIL(g_flip_done == g_flip_in);  /* one flip in flight: the game runs at most a frame ahead */
    g_flip_in++;
    pthread_mutex_unlock(&g_gm);
    GeItem it;
    memset(&it, 0, sizeof(it));
    it.present = 1;
    it.fn = present;
    it.frame = frame;
    it.now = now_us;
    it.addr = addr;
    it.stride = stride;
    it.format = format;
    ge_push(&it);
}
#else
void rt_ge_submit_list(uint32_t id, uint32_t list, uint32_t stall) { g_ge_submitted = id; rt_ge_run(list, stall); }
void rt_ge_submit_present(RtGePresentFn present, uint64_t frame, uint64_t now_us, uint32_t addr, uint32_t stride,
                          uint32_t format) {
    if (present(frame, now_us, addr, stride, format)) g_ge_closed = 1;
}
int rt_ge_list_done(uint32_t id) { (void)id; return 1; }
void rt_ge_wait_list(uint32_t id) { (void)id; }
void rt_ge_wait_idle(void) {}
#endif

static const char *prim_names[8] = { "points", "lines", "line strip", "triangles", "tri strip", "tri fan", "sprites", "keep" };

static void print_table(const char *title, const GeCount *t, int n, const char *fmt) {
    printf("  %s:", title);
    for (int i = 0; i < n && t[i].count; i++) { printf(" "); printf(fmt, t[i].key); printf("x%u", t[i].count); }
    printf("\n");
}

void rt_ge_report(void) {
    rt_ge_wait_idle();
    printf("[ge] %u lists, %u prims (%llu vertices), %u through-mode, %u clears, %u lit, %u skinned, %u morphed, %u patches, %u transfers, %u stalls, %u runaway\n",
           ge_stats.lists, ge_stats.prims, (unsigned long long)ge_stats.vertices, ge_stats.through, ge_stats.clears, ge_stats.lit,
           ge_stats.skinned, ge_stats.morphed, ge_stats.patches, ge_stats.transfers, ge_stats.stalls, ge_stats.runaway);
    printf("  renderer: %llu vertices transformed, %llu draws reused the previous setup, %llu triangles queued, %llu pixels shaded, "
           "%llu written; %llu flushes of %llu queued primitives\n",
           (unsigned long long)ge_stats.verts_xformed, (unsigned long long)ge_stats.setups_reused, (unsigned long long)ge_stats.tris_raster,
           (unsigned long long)ge_stats.px_shaded, (unsigned long long)ge_stats.px_written,
           (unsigned long long)ge_stats.flushes, (unsigned long long)ge_stats.jobs);
    printf("  flushes by reason: list end %llu, texture %llu, target %llu, transfer %llu, clut %llu, trace %llu\n",
           (unsigned long long)ge_stats.flush_why[FLUSH_LIST_END], (unsigned long long)ge_stats.flush_why[FLUSH_TEXTURE],
           (unsigned long long)ge_stats.flush_why[FLUSH_TARGET],
           (unsigned long long)ge_stats.flush_why[FLUSH_TRANSFER], (unsigned long long)ge_stats.flush_why[FLUSH_CLUT],
           (unsigned long long)ge_stats.flush_why[FLUSH_TRACE]);
    ge_soft_report();
    printf("  primitives:");
    for (int i = 0; i < 8; i++) if (ge_stats.prim_type[i]) printf(" %s=%u", prim_names[i], ge_stats.prim_type[i]);
    printf("\n");
    print_table("vertex types", ge_stats.vtypes, GE_STAT_SLOTS, "%06X");
    print_table("texture fmt|swz<<8|clutfmt<<12", ge_stats.texfmts, GE_STAT_SLOTS, "%04X");
    print_table("blend modes", ge_stats.blends, GE_STAT_SLOTS, "%06X");
    print_table("framebuffer fmt|addr<<4", ge_stats.fbfmts, GE_STAT_SLOTS, "%07X");
    printf("  commands used:");
    for (int i = 0; i < 256; i++) if (ge_stats.cmds[i]) printf(" %02X", i);
    printf("\n");
}

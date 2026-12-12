/* Xbox 360 host: included by rt_host.c in place of the SDL3 window when _XBOX is defined.
 *
 * Video: the software renderer's PSP framebuffer (480x272) is converted to a linear
 * A8R8G8B8 texture and drawn as one textured quad on a 1280x720 back buffer. The 360 has no
 * fixed-function pipeline, so a tiny vertex/pixel shader pair is compiled at start-up.
 * Pacing: identical to the SDL window (virtual time held to the wall clock).
 * Input: XInput pads, PSP layout (A = cross, B = circle, X = square, Y = triangle, LB/LT = L,
 * RB/RT = R, Start = start, Back = select, D-pad, left stick = analog, right stick = evade).
 * Hold Back + Start + LB + RB for two seconds to quit to the dashboard.
 * A movie is skipped with Start or A. */

#include <xtl.h>
#include <xinput2.h>
#include <d3d9.h>
#include <d3dx9.h>

static IDirect3D9 *g_d3d;
static IDirect3DDevice9 *g_dev;
static IDirect3DTexture9 *g_tex[2];
static int g_tex_ix;
static IDirect3DVertexShader9 *g_vs;
static IDirect3DPixelShader9 *g_ps;
static IDirect3DVertexDeclaration9 *g_decl;
static int g_win;  /* "a window is open": real-time mode, as with SDL */
static int g_quit;
static int g_anchored;
static uint64_t g_wall0, g_virt0;
static uint64_t g_skips_made, g_skips_capped, g_skipped_us;
static uint64_t g_last_frame, g_title_t, g_title_frame;
static uint32_t g_eat;          /* buttons held when a movie was skipped: ignored until released */
static int g_movie_on, g_skip_req;
static uint32_t g_prev_pad;
static uint64_t g_quit_combo_since;
static uint64_t g_rumble_end;
static int g_rumbling;

static uint64_t now_us(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000u + (uint64_t)((c.QuadPart % f.QuadPart) * 1000000 / f.QuadPart);
}

/* Sleep() has 1 ms granularity: sleep most of it, spin the rest. */
static void precise_sleep_us(uint64_t us) {
    uint64_t end = now_us() + us;
    if (us > 2000) Sleep((DWORD)((us - 1000) / 1000));
    while (now_us() < end) YieldProcessor();
}

static const char k_vs_src[] =
    "struct V { float4 p : POSITION; float2 t : TEXCOORD0; };\n"
    "V main(float2 p : POSITION, float2 t : TEXCOORD0) { V o; o.p = float4(p, 0, 1); o.t = t; return o; }\n";
static const char k_ps_src[] =
    "sampler s : register(s0);\n"
    "float4 main(float2 t : TEXCOORD0) : COLOR { return tex2D(s, t); }\n";

static int compile_shaders(void) {
    ID3DXBuffer *code = NULL, *err = NULL;
    if (FAILED(D3DXCompileShader(k_vs_src, sizeof(k_vs_src) - 1, NULL, NULL, "main", "vs_3_0", 0, &code, &err, NULL))) {
        fprintf(stderr, "[host] vertex shader: %s\n", err ? (const char *)err->GetBufferPointer() : "?");
        return 0;
    }
    g_dev->CreateVertexShader((const DWORD *)code->GetBufferPointer(), &g_vs);
    code->Release();
    if (FAILED(D3DXCompileShader(k_ps_src, sizeof(k_ps_src) - 1, NULL, NULL, "main", "ps_3_0", 0, &code, &err, NULL))) {
        fprintf(stderr, "[host] pixel shader: %s\n", err ? (const char *)err->GetBufferPointer() : "?");
        return 0;
    }
    g_dev->CreatePixelShader((const DWORD *)code->GetBufferPointer(), &g_ps);
    code->Release();
    static const D3DVERTEXELEMENT9 el[] = {
        { 0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
        { 0, 8, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
        D3DDECL_END()
    };
    g_dev->CreateVertexDeclaration(el, &g_decl);
    return g_vs && g_ps && g_decl;
}

int rt_host_init(const HostOptions *o) {
    g_o = *o;
    if (g_o.input && !load_script(g_o.input)) return 0;
    setup_refresh();
    if (g_o.record_input && !rec_open(g_o.record_input)) return 0;
    if (!g_o.window) return 1;  /* headless (benchmarks, replays) */
    g_d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!g_d3d) { fprintf(stderr, "[host] Direct3DCreate9 failed\n"); return 0; }
    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 1280;
    pp.BackBufferHeight = 720;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1;
    pp.EnableAutoDepthStencil = FALSE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;  /* pacing follows the game's own vblanks */
    if (FAILED(g_d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &g_dev))) {
        fprintf(stderr, "[host] CreateDevice failed\n");
        return 0;
    }
    for (int i = 0; i < 2; i++)
        if (FAILED(g_dev->CreateTexture(DISP_W, DISP_H, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DPOOL_DEFAULT, &g_tex[i], NULL))) {
            fprintf(stderr, "[host] CreateTexture failed\n");
            return 0;
        }
    if (!compile_shaders()) return 0;
    g_win = 1;
    g_dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    g_dev->Present(NULL, NULL, NULL, NULL);
    g_title_t = now_us();
    printf("[host] Xbox 360: 1280x720, software renderer; Back+Start+LB+RB (hold) quits\n");
    return 1;
}

void rt_host_shutdown(void) {
    rt_host_record_close();
    rt_gpu_shutdown();
    if (g_skips_made)
        printf("[host] %llu virtual-time skips: %.1f ms in all; %llu shortened\n", (unsigned long long)g_skips_made,
               g_skipped_us / 1000.0, (unsigned long long)g_skips_capped);
    rt_host_rumble(0, 0);
    if (g_decl) g_decl->Release();
    if (g_ps) g_ps->Release();
    if (g_vs) g_vs->Release();
    for (int i = 0; i < 2; i++) if (g_tex[i]) g_tex[i]->Release();
    if (g_dev) g_dev->Release();
    if (g_d3d) g_d3d->Release();
    g_dev = NULL;
    g_d3d = NULL;
    g_win = 0;
}

static void upload(uint32_t addr, uint32_t stride, uint32_t format) {
    IDirect3DTexture9 *t = g_tex[g_tex_ix];
    g_tex_ix ^= 1;
    g_dev->BlockUntilIdle();  /* the texture the GPU drew from two frames ago is free; cheap at 480x272 */
    D3DLOCKED_RECT lr;
    if (FAILED(t->LockRect(0, &lr, NULL, 0))) return;
    for (int y = 0; y < DISP_H; y++) {
        uint32_t *o = (uint32_t *)((uint8_t *)lr.pBits + (size_t)y * lr.Pitch);
        if (format == 3) {
            /* PSP 8888: bytes R, G, B, A in memory */
            const uint8_t *p = rt_ptr(addr + (uint32_t)y * stride * 4);
            for (int x = 0; x < DISP_W; x++, p += 4) o[x] = 0xFF000000u | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
            continue;
        }
        const uint8_t *p = rt_ptr(addr + (uint32_t)y * stride * 2);
        for (int x = 0; x < DISP_W; x++, p += 2) {
            uint32_t v = p[0] | (p[1] << 8), r, g, b;
            if (format == 0) { r = v & 31; g = (v >> 5) & 63; b = (v >> 11) & 31; r = (r << 3) | (r >> 2); g = (g << 2) | (g >> 4); b = (b << 3) | (b >> 2); }
            else if (format == 1) { r = v & 31; g = (v >> 5) & 31; b = (v >> 10) & 31; r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2); }
            else { r = (v & 15) * 17; g = ((v >> 4) & 15) * 17; b = ((v >> 8) & 15) * 17; }
            o[x] = 0xFF000000u | r << 16 | g << 8 | b;  /* a native store gives the A,R,G,B bytes the 360 wants */
        }
    }
    t->UnlockRect(0);  /* draw() shows g_tex[g_tex_ix ^ 1], the one just filled */
}

static void draw(void) {
    /* letterbox 480:272 (1.765) inside 16:9: the PSP screen is a hair narrower */
    const float sx = (DISP_W / (float)DISP_H) / (1280.0f / 720.0f), sy = 1.0f;
    const float v[16] = { -sx, sy, 0, 0,   sx, sy, 1, 0,   -sx, -sy, 0, 1,   sx, -sy, 1, 1 };
    g_dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    g_dev->SetVertexDeclaration(g_decl);
    g_dev->SetVertexShader(g_vs);
    g_dev->SetPixelShader(g_ps);
    g_dev->SetTexture(0, g_tex[g_tex_ix ^ 1]);
    DWORD filt = g_o.nearest ? D3DTEXF_POINT : D3DTEXF_LINEAR;
    g_dev->SetSamplerState(0, D3DSAMP_MINFILTER, filt);
    g_dev->SetSamplerState(0, D3DSAMP_MAGFILTER, filt);
    g_dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    g_dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    g_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, 4 * sizeof(float));
    g_dev->SetTexture(0, NULL);
    g_dev->Present(NULL, NULL, NULL, NULL);
}

static void poll_system(void);

int rt_host_present(uint64_t frame, uint32_t addr, uint32_t stride, uint32_t format) {
    g_last_frame = frame;
    if (!g_win) return 0;
    if (addr && stride) upload(addr, stride, format);
    draw();
    poll_system();
    uint64_t t = now_us();
    if (t - g_title_t >= 5000000) {
        printf("[host] %.1f fps (frame %llu)\n", (frame - g_title_frame) * 1e6 / (double)(t - g_title_t), (unsigned long long)frame);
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

/* Rumble timeout and the quit combo; called every frame and while idling. */
static void poll_system(void) {
    uint64_t t = now_us();
    if (g_rumbling && t >= g_rumble_end) {
        XINPUT_VIBRATION vib = { 0, 0 };
        for (DWORD i = 0; i < 4; i++) XInputSetState(i, &vib);
        g_rumbling = 0;
    }
    XINPUT_STATE st;
    if (XInputGetState(0, &st) != ERROR_SUCCESS) { g_quit_combo_since = 0; return; }
    const WORD combo = XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER;
    if ((st.Gamepad.wButtons & combo) == combo) {
        if (!g_quit_combo_since) g_quit_combo_since = t;
        else if (t - g_quit_combo_since > 2000000) g_quit = 1;
    } else {
        g_quit_combo_since = 0;
    }
}

void rt_host_rumble(float strength, int ms) {
    if (strength < 0) strength = 0;
    if (strength > 1) strength = 1;
    XINPUT_VIBRATION vib;
    vib.wLeftMotorSpeed = vib.wRightMotorSpeed = (WORD)(strength * 65535.0f);
    for (DWORD i = 0; i < 4; i++) XInputSetState(i, &vib);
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

static int stick8(SHORT v) { return ((int)v + 32768) >> 8; }

static int live_input(uint32_t *out_b, int *lx, int *ly, uint64_t now_virt_us) {
    (void)now_virt_us;
    if (!g_win) return 0;
    uint32_t b = 0;
    int ax = 128, ay = 128;
    uint32_t pad_now = 0;
    for (DWORD i = 0; i < 4; i++) {
        XINPUT_STATE st;
        if (XInputGetState(i, &st) != ERROR_SUCCESS) continue;
        const XINPUT_GAMEPAD *g = &st.Gamepad;
        WORD w = g->wButtons;
        pad_now |= w;
        if (w & XINPUT_GAMEPAD_A) b |= PSP_CROSS;
        if (w & XINPUT_GAMEPAD_B) b |= PSP_CIRCLE;
        if (w & XINPUT_GAMEPAD_X) b |= PSP_SQUARE;
        if (w & XINPUT_GAMEPAD_Y) b |= PSP_TRIANGLE;
        if (w & XINPUT_GAMEPAD_START) b |= PSP_START;
        if (w & XINPUT_GAMEPAD_BACK) b |= PSP_SELECT;
        if (w & XINPUT_GAMEPAD_DPAD_UP) b |= PSP_UP;
        if (w & XINPUT_GAMEPAD_DPAD_DOWN) b |= PSP_DOWN;
        if (w & XINPUT_GAMEPAD_DPAD_LEFT) b |= PSP_LEFT;
        if (w & XINPUT_GAMEPAD_DPAD_RIGHT) b |= PSP_RIGHT;
        if ((w & XINPUT_GAMEPAD_LEFT_SHOULDER) || g->bLeftTrigger > 64) b |= PSP_LTRIGGER;
        if ((w & XINPUT_GAMEPAD_RIGHT_SHOULDER) || g->bRightTrigger > 64) b |= PSP_RTRIGGER;
        int x = g->sThumbLX, y = g->sThumbLY;
        if (abs(x) > 7849 || abs(y) > 7849) { ax = stick8(g->sThumbLX); ay = 255 - stick8(g->sThumbLY); }  /* XInput y is up */
        if (!g_o.no_stick_evade) {
            int rx = g->sThumbRX, ry = g->sThumbRY;
            if ((long long)rx * rx + (long long)ry * ry > 16000LL * 16000) {
                b |= PSP_LTRIGGER | PSP_RTRIGGER;
                ax = stick8(g->sThumbRX);
                ay = 255 - stick8(g->sThumbRY);
            }
        }
    }
    /* movie skip: a fresh press of Start or A */
    uint32_t pressed = pad_now & ~g_prev_pad;
    g_prev_pad = pad_now;
    if (g_movie_on && (pressed & (XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_A))) {
        g_skip_req = 1;
        g_eat |= b & (PSP_START | PSP_CROSS);  /* the press skips the movie, the game doesn't see it */
    }
    g_eat &= b;
    b &= ~g_eat;
    *out_b = b;
    *lx = ax;
    *ly = ay;
    return 1;
}

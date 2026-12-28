#include "screen.h"

#include "p3fes_shaders.h"  // xsdk_add_shaders: blit_vert, blit_frag
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/present.h"
#include "xsdk/shader.h"
#include "xsdk/text.h"
#include "xsdk/texture.h"
#include "xsdk/thread.h"

#include <cstdio>
#include <cstring>

namespace p3fes360 {

using namespace p3fes;

namespace {
constexpr std::uint32_t kTimeoutMs = 2000;
constexpr unsigned kQuads = 2, kQuadBytes = 64;

bool good(const char* what, NTSTATUS st) {
    if (NT_SUCCESS(st)) return true;
    std::printf("[screen] %s: 0x%08X\n", what, static_cast<unsigned>(st));
    return false;
}
} // namespace

struct Screen::Gpu {
    XsdkShader vs{}, ps{};
    XsdkSamplerState sampler{};
    XsdkTexture tex[kQuads]{};
    std::uint32_t tw[kQuads] = {}, th[kQuads] = {}, fence[kQuads] = {};
    volatile std::uint32_t* quads = nullptr;
    std::uint32_t w = 0, h = 0;  // the display's
    unsigned at = 0;
    bool any = false;
    std::vector<std::uint32_t> picture;
    std::string text;
};

bool Screen::open(unsigned hardware_thread, bool wide) {
    wide_ = wide;
    thread_ = std::thread([this, hardware_thread] { run(hardware_thread); });
    while (state_.load() == 0) xsdk_thread_sleep(1);
    return state_.load() > 0;
}

void Screen::close() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void Screen::show(const gs::Frame& f) {
    if (f.empty()) return;
    const std::lock_guard lock(m_);
    if (fresh_) dropped_.fetch_add(1, std::memory_order_relaxed);
    waiting_.resize(f.rgba.size());
    for (std::size_t i = 0; i < f.rgba.size(); ++i) {
        const std::uint32_t c = f.rgba[i];
        waiting_[i] = 0xFF000000u | (c & 0xFFu) << 16 | (c & 0xFF00u) | (c >> 16 & 0xFFu);
    }
    w_ = f.width;
    h_ = f.height;
    fresh_ = true;
}

void Screen::say(const std::string& text) {
    const std::lock_guard lock(m_);
    text_ = text;
}

bool Screen::lend(std::uint32_t w, std::uint32_t h) {
    if (state_.load() <= 0 || display_w_ != w || display_h_ != h) return false;
    lent_ = 1;
    while (lent_.load() == 1 && state_.load() > 0) xsdk_thread_sleep(1);
    return lent_.load() == 2;
}

void Screen::take_back() { lent_ = 0; }

bool Screen::start(Gpu& g) {
    if (!good("xsdk_gpu_open", xsdk_gpu_open())) return false;
    static const XsdkVertexElement layout[] = {
        {.usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0},
        {.usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8},
    };
    static const std::uint32_t stride[1] = {16};
    if (!good("vertex shader", xsdk_shader_load(&g.vs, blit_vert.container, blit_vert.container_bytes)) ||
        !good("pixel shader", xsdk_shader_load(&g.ps, blit_frag.container, blit_frag.container_bytes)) ||
        !good("vertex layout", xsdk_shader_set_vertex_layout(&g.vs, layout, 2, stride)))
        return false;
    XsdkSampler s;
    std::memset(&s, 0, sizeof s);
    s.address_u = s.address_v = s.address_w = XSDK_ADDRESS_CLAMP;
    s.mag_filter = s.min_filter = XSDK_FILTER_LINEAR;
    s.mip_filter = XSDK_FILTER_POINT;
    xsdk_texture_sampler_state(&g.sampler, &s);
    g.quads = static_cast<volatile std::uint32_t*>(xsdk_gpu_alloc(64 * 1024));
    if (!g.quads) {
        std::printf("[screen] no GPU memory\n");
        return false;
    }
    if (!good("xsdk_text_open", xsdk_text_open())) return false;
    if (!good("xsdk_present_open", xsdk_present_open(XSDK_DISPLAY_720P, 3, 1, &g.w, &g.h))) return false;
    display_w_ = g.w;
    display_h_ = g.h;
    std::printf("[screen] %ux%u\n", static_cast<unsigned>(g.w), static_cast<unsigned>(g.h));
    return true;
}

bool Screen::present(Gpu& g) {
    std::uint32_t w = 0, h = 0;
    {
        const std::lock_guard lock(m_);
        if (fresh_) {
            g.picture.swap(waiting_);
            w = w_;
            h = h_;
            fresh_ = false;
        }
        g.text = text_;
    }
    if (w) {
        const unsigned k = g.at ^ 1u;
        if (g.fence[k]) xsdk_gpu_wait(g.fence[k], kTimeoutMs);  // no queued draw reads this texture any more
        if (g.tw[k] != w || g.th[k] != h) {
            if (g.tw[k]) xsdk_texture_free(&g.tex[k]);
            g.tw[k] = g.th[k] = 0;
            if (!good("texture", xsdk_texture_create(&g.tex[k], XSDK_FORMAT_A8R8G8B8, w, h, 1, false))) return false;
            g.tw[k] = w;
            g.th[k] = h;
        }
        xsdk_texture_upload(&g.tex[k], 0, g.picture.data(), w * 4);
        xsdk_gpu_invalidate(g.tex[k].address, g.tex[k].size_bytes);
        // The game's picture is 4:3 however many lines it has; clip space is y up, v = 0 the first row.
        const float x = wide_ ? 1.0f : (4.0f / 3.0f) / (static_cast<float>(g.w) / static_cast<float>(g.h));
        const float v[16] = {-x, 1, 0, 0, x, 1, 1, 0, -x, -1, 0, 1, x, -1, 1, 1};
        volatile std::uint32_t* q = g.quads + k * kQuadBytes / 4;
        for (unsigned i = 0; i < 16; ++i) {
            std::uint32_t bits;
            std::memcpy(&bits, &v[i], 4);
            q[i] = bits;
        }
        xsdk_gpu_invalidate(xsdk_gpu_address(const_cast<std::uint32_t*>(q)), kQuadBytes);
        g.at = k;
        g.any = true;
        shown_.fetch_add(1, std::memory_order_relaxed);
    }
    std::uint32_t buffer = 0;
    if (!good("xsdk_present_begin", xsdk_present_begin(&buffer, kTimeoutMs))) return false;
    xsdk_gpu_set_target(g.w, g.h);
    if (g.any) {
        xsdk_gpu_set_shaders(&g.vs, &g.ps);
        xsdk_built_shader_set_literals(&blit_vert);
        xsdk_built_shader_set_literals(&blit_frag);
        xsdk_gpu_set_texture(BLIT_FRAG_SAMPLER_0_0, &g.tex[g.at], &g.sampler);
        xsdk_gpu_set_vertices(0, xsdk_gpu_address(const_cast<std::uint32_t*>(g.quads)) + g.at * kQuadBytes, kQuadBytes);
        xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
    }
    if (!g.text.empty()) xsdk_text_draw(64, 64, 1, 0xFFFFFFFFu, g.text.c_str());
    xsdk_gpu_resolve(buffer, g.w, g.h, 0xFF000000u);
    if (g.any) g.fence[g.at] = xsdk_gpu_fence();
    xsdk_present_end();
    return true;
}

void Screen::run(unsigned hardware_thread) {
    xsdk_thread_move(hardware_thread);
    Gpu g;
    if (!start(g)) {
        state_ = -1;
        return;
    }
    state_ = 1;
    while (!stop_) {
        if (lent_.load() == 1) {
            xsdk_gpu_wait(xsdk_gpu_fence(), kTimeoutMs);
            g.any = false;  // the last picture is old by the time the GPU is back
            lent_ = 2;
        }
        if (lent_.load()) {
            xsdk_thread_sleep(5);
            continue;
        }
        if (!present(g)) break;
    }
    state_ = -1;
    // The exit closes the display and the GPU and frees what they hold.
}

} // namespace p3fes360

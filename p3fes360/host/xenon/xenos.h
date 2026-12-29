// The console's GPU as the GS renderer's device (gpu/device.h), through xsdk. One thread at a time, after the screen
// lent the GPU (screen.h) and before it takes it back.
#pragma once
#include "gpu/device.h"

#include "xsdk/gpu.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

#include <deque>
#include <map>
#include <string>
#include <vector>

namespace p3fes360 {

class Xenos final : public gpu::Device {
public:
    // False, logged, when something is missing: then nothing was drawn and the GPU can go back.
    bool open();
    // Waits for the GPU and frees what open and the drawing took.
    void close();

    bool new_image(gpu::Image& out, std::uint32_t w, std::uint32_t h) override { return make(out, w, h, false); }
    void filled(const gpu::Image& i) override;
    bool new_copy(gpu::Image& out, std::uint32_t w, std::uint32_t h) override { return make(out, w, h, true); }
    void drop(const gpu::Image& i) override;
    void settle() override;
    volatile std::uint32_t* vertices(std::uint32_t& room) override;
    void draw(const gpu::State& s, std::uint32_t first, std::uint32_t count) override;
    void copy_out(const gpu::Surface& from, const gpu::Image& to) override;
    void show(const gpu::Surface& from, std::uint32_t y, bool last) override;

    // Since the last call: how long this thread waited for the GPU, and what went wrong.
    std::string report();

private:
    struct Stored {
        XsdkTexture texture{};
        std::uint32_t at = 0, pages = 0;  // of the pool
    };
    struct Leaving {
        std::uint32_t fence = 0, at = 0, pages = 0;  // fence 0: none was asked for since
    };
    static constexpr std::uint32_t kPage = 4096, kChunk = 16u << 20, kChunks = 6;
    static constexpr std::uint32_t kBlocks = 8, kBlockVertices = 16384;

    bool make(gpu::Image& out, std::uint32_t w, std::uint32_t h, bool tiled);
    bool take(std::uint32_t pages, std::uint32_t& at);
    void give(std::uint32_t at, std::uint32_t pages);
    void reclaim(bool wait);
    std::uint32_t fence();
    void wait(std::uint32_t fence);
    void target(const gpu::Surface& s);

    XsdkShader vertex_{}, textured_{}, plain_{}, vertex_over_{}, over_{};  // the last two: over what is there, by its alpha
    XsdkSamplerState samplers_[8]{};
    XsdkDepthStencilState depths_[7]{};
    volatile std::uint32_t* ring_ = nullptr;
    std::uint32_t block_ = 0, fences_[kBlocks] = {};
    std::vector<volatile std::uint32_t*> chunks_;
    std::map<std::uint32_t, std::uint32_t> free_;  // pages from a page on; chunk n starts at page n * 2 chunks' pages
    std::deque<Leaving> leaving_;
    std::map<std::uint32_t, Stored> images_;
    std::uint32_t next_ = 1;
    std::uint32_t front_ = 0;  // where the picture being shown goes; 0: nowhere
    bool ready_ = false;  // the target, and `now_` with it, hold
    gpu::State now_;
    std::uint64_t waited_us_ = 0;
    unsigned timeouts_ = 0, no_memory_ = 0;
};

} // namespace p3fes360

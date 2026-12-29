#include "xenos.h"

#include "p3fes_shaders.h"  // xsdk_add_shaders: gs_vert, gs_frag and so on
#include "xsdk/kernel.h"
#include "xsdk/present.h"

#include <time.h>

#include <cstdio>
#include <cstring>
#include <utility>

namespace p3fes360 {

using namespace gpu;

namespace {

constexpr u32 kTimeoutMs = 2000, kVertexBytes = kVertexWords * 4, kConstants = sizeof(Constants) / 16;

bool good(const char* what, NTSTATUS st) {
    if (NT_SUCCESS(st)) return true;
    std::printf("[gpu] %s: 0x%08X\n", what, static_cast<unsigned>(st));
    return false;
}

u64 now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<u64>(ts.tv_sec) * 1'000'000u + static_cast<u64>(ts.tv_nsec) / 1000u;
}

u32 factor(Factor f) {
    static constexpr u32 kFactors[] = {XSDK_BLEND_ZERO, XSDK_BLEND_ONE, XSDK_BLEND_SRC_ALPHA, XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
                                       XSDK_BLEND_DST_ALPHA, XSDK_BLEND_ONE_MINUS_DST_ALPHA, XSDK_BLEND_CONSTANT_ALPHA, XSDK_BLEND_ONE_MINUS_CONSTANT_ALPHA};
    return kFactors[static_cast<unsigned>(f)];
}

u32 depth_index(const State& s) { return s.depth_test ? 1 + static_cast<u32>(s.compare) * 2 + s.depth_write : 0; }

} // namespace

Xenos::Kind Xenos::kind(const State& s) {
    if (s.mean) return kMean;
    if (s.under) return kOver;
    if (!s.image) return s.k.tests() ? kPlain : kPlainOpen;
    return s.k.usual() ? kUsual : s.k.tests() ? kTextured : kOpen;
}

namespace {
const auto& program(u32 kind) {
    static const decltype(&gs_frag) kPrograms[] = {&gs_plain_frag, &gs_frag, &gs_over_frag, &gs_plain_open_frag, &gs_open_frag, &gs_usual_frag, &gs_mean_frag};
    return *kPrograms[kind];
}
} // namespace

bool Xenos::open() {
    static const XsdkVertexElement layout[] = {
        {.usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 0},
        {.usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_UBYTE4N, .offset_bytes = 16},
        {.usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 20},
    };
    static const std::uint32_t stride[1] = {kVertexBytes};
    if (!good("vertex shader", xsdk_shader_load(&vertex_, gs_vert.container, gs_vert.container_bytes)) ||
        !good("vertex shader over", xsdk_shader_load(&vertex_over_, gs_over_vert.container, gs_over_vert.container_bytes)) ||
        !good("vertex layout over", xsdk_shader_set_vertex_layout(&vertex_over_, layout, 3, stride)) ||
        !good("vertex layout", xsdk_shader_set_vertex_layout(&vertex_, layout, 3, stride)))
        return false;
    for (u32 i = 0; i < kKinds; ++i)
        if (!good("pixel shader", xsdk_shader_load(&pixel_[i], program(i).container, program(i).container_bytes))) return false;
    ring_ = xsdk_gpu_alloc(kBlocks * kBlockVertices * kVertexBytes);
    index_ring_ = reinterpret_cast<volatile u16*>(xsdk_gpu_alloc(kBlocks * kBlockIndices * 2));
    volatile u32* const stage = xsdk_gpu_alloc(4096);  // a page to itself: the GPU writes there and reads the others
    if (!ring_ || !index_ring_ || !stage) {
        std::printf("[gpu] no memory for vertices\n");
        return false;
    }
    *stage = kIdle;
    stage_ = stage;
    for (unsigned i = 0; i < 8; ++i) {
        XsdkSampler s;
        std::memset(&s, 0, sizeof s);
        s.mag_filter = s.min_filter = i & 4 ? XSDK_FILTER_LINEAR : XSDK_FILTER_POINT;
        s.mip_filter = XSDK_FILTER_POINT;
        s.address_u = i & 1 ? XSDK_ADDRESS_WRAP : XSDK_ADDRESS_CLAMP;
        s.address_v = i & 2 ? XSDK_ADDRESS_WRAP : XSDK_ADDRESS_CLAMP;
        s.address_w = XSDK_ADDRESS_CLAMP;
        xsdk_texture_sampler_state(&samplers_[i], &s);
    }
    for (unsigned i = 0; i < 7; ++i) {
        static constexpr u32 kCompares[] = {XSDK_COMPARE_ALWAYS, XSDK_COMPARE_GREATER_EQUAL, XSDK_COMPARE_GREATER};
        XsdkDepthStencil d;
        std::memset(&d, 0, sizeof d);
        d.stencil_compare = XSDK_COMPARE_ALWAYS;
        d.depth_compare = XSDK_COMPARE_ALWAYS;
        if (i) d.depth_test = true, d.depth_write = !(i & 1), d.depth_compare = kCompares[(i - 1) / 2];
        xsdk_gpu_depth_stencil_state(&depths_[i], &d);
    }
    xsdk_gpu_set_resolve_clears(false, false);  // the game's surfaces stay in eDRAM from picture to picture
    return true;
}

void Xenos::close() {
    wait(fence());
    reclaim(true);
    xsdk_gpu_set_resolve_clears(true, true);
    for (volatile u32* c : chunks_) xsdk_gpu_free(c);
    chunks_.clear();
    free_.clear();
    images_.clear();
    if (ring_) xsdk_gpu_free(ring_);
    ring_ = nullptr;
    if (stage_) xsdk_gpu_free(std::exchange(stage_, nullptr));
    if (index_ring_) xsdk_gpu_free(reinterpret_cast<volatile u32*>(index_ring_));
    index_ring_ = nullptr;
    for (XsdkShader& s : pixel_) xsdk_shader_free(&s);
    xsdk_shader_free(&vertex_over_);
    xsdk_shader_free(&vertex_);
}

// ---- memory --------------------------------------------------------------------------------------------------------

u32 Xenos::fence() {
    const u32 f = xsdk_gpu_fence();
    for (auto i = leaving_.rbegin(); i != leaving_.rend() && !i->fence; ++i) i->fence = f;
    return f;
}

void Xenos::wait(u32 f) {
    if (!f || xsdk_gpu_fence_done(f)) return;
    const u64 t0 = now_us();
    if (!NT_SUCCESS(xsdk_gpu_wait(f, kTimeoutMs))) ++timeouts_;
    waited_us_ += now_us() - t0;
}

void Xenos::give(u32 at, u32 pages) {
    auto after = free_.lower_bound(at);
    if (after != free_.end() && after->first == at + pages) {
        pages += after->second;
        after = free_.erase(after);
    }
    if (after != free_.begin()) {
        const auto before = std::prev(after);
        if (before->first + before->second == at) {
            before->second += pages;
            return;
        }
    }
    free_.emplace(at, pages);
}

void Xenos::reclaim(bool all) {
    while (!leaving_.empty()) {
        const Leaving l = leaving_.front();
        if (all) wait(l.fence);
        else if (!l.fence || !xsdk_gpu_fence_done(l.fence)) return;
        give(l.at, l.pages);
        leaving_.pop_front();
    }
}

bool Xenos::take(u32 pages, u32& at) {
    for (auto i = free_.begin(); i != free_.end(); ++i) {
        if (i->second < pages) continue;
        at = i->first;
        const u32 rest = i->second - pages;
        free_.erase(i);
        if (rest) free_.emplace(at + pages, rest);
        return true;
    }
    return false;
}

bool Xenos::make(Image& out, u32 w, u32 h, bool tiled) {
    Stored s;
    if (!good("texture", xsdk_texture_init(&s.texture, XSDK_FORMAT_R8G8B8A8, w, h, 1, tiled))) return false;
    s.pages = (s.texture.size_bytes + kPage - 1) / kPage;
    reclaim(false);
    if (!take(s.pages, s.at)) {
        volatile u32* const more = chunks_.size() < kChunks && s.pages <= kChunk / kPage ? xsdk_gpu_alloc(kChunk) : nullptr;
        if (more) {
            give(static_cast<u32>(chunks_.size()) * 2 * (kChunk / kPage), kChunk / kPage);  // apart, so that none runs into the next
            chunks_.push_back(more);
        }
        if (!more || !take(s.pages, s.at)) {
            ++no_memory_;
            return false;
        }
    }
    const u32 per = 2 * (kChunk / kPage);
    volatile u32* const texels = chunks_[s.at / per] + s.at % per * (kPage / 4);
    xsdk_texture_attach(&s.texture, texels);
    out.id = next_++;
    out.w = w;
    out.h = h;
    out.pitch = s.texture.pitch;
    out.texels = tiled ? nullptr : texels;
    images_.emplace(out.id, s);
    return true;
}

void Xenos::filled(const Image& i) {
    const XsdkTexture& t = images_.at(i.id).texture;
    xsdk_gpu_invalidate(t.address, t.size_bytes);
}

void Xenos::drop(const Image& i) {
    const auto at = images_.find(i.id);
    if (at == images_.end()) return;
    leaving_.push_back({0, at->second.at, at->second.pages});
    images_.erase(at);
}

void Xenos::settle() {
    fence();
    reclaim(true);
}

gpu::Device::Room Xenos::room() {
    fences_[block_] = fence();
    block_ = (block_ + 1) % kBlocks;
    wait(fences_[block_]);
    vertices_ = indices_ = new_vertices_ = new_indices_ = 0;
    return {ring_ + std::size_t{block_} * kBlockVertices * kVertexWords, index_ring_ + std::size_t{block_} * kBlockIndices, kBlockVertices, kBlockIndices};
}

void Xenos::written(u32 vertices, u32 indices) {
    new_vertices_ = vertices;
    new_indices_ = indices;
}

// ---- where the GPU's time goes -------------------------------------------------------------------------------------

// The GPU says what it comes to by a word in memory, once what was before is done, and the processor looks at the word
// now and then. In Xenia that is the thread that turns the console's commands into the PC's, not the PC's GPU.
void Xenos::mark(Stage s) {
    if (marked_ == s) return;
    marked_ = s;
    xsdk_gpu_write_word(xsdk_gpu_address(const_cast<u32*>(stage_)), s);
}

void Xenos::look() {
    volatile u32* const at = stage_;
    if (!at) return;
    const u32 s = *at;
    looks_[s < kStages ? s : u32{kOther}].fetch_add(1, std::memory_order_relaxed);
}

std::string Xenos::time_told() {
    static constexpr const char* kNames[] = {"nothing to do", "shadows and small pictures", "opaque", "blended", "copies", "to the screen"};
    u32 n[kStages], all = 0;
    for (u32 i = 0; i < kStages; ++i) all += n[i] = looks_[i].exchange(0, std::memory_order_relaxed);
    busy_ = all ? 100 - (n[kIdle] * 100 + all / 2) / all : 0;
    std::string out;
    for (u32 i = 0; all && i < kStages; ++i)
        out += (i ? ", " : "") + std::string(kNames[i]) + " " + std::to_string((n[i] * 100 + all / 2) / all) + "%";
    char line[120];
    std::snprintf(line, sizeof line, "%s%u draws, %u changes of shader, %u copies out of eDRAM", out.empty() ? "" : "; ", draws_, shaders_, copies_);
    draws_ = shaders_ = copies_ = 0;
    return out + line;
}

// ---- drawing -------------------------------------------------------------------------------------------------------

void Xenos::target(const Surface& s) {
    if (ready_ && now_.to == s) return;
    xsdk_gpu_set_target_at(s.w, s.h, s.color, s.depth);
    ready_ = false;  // what the target undoes, and a copy before it: everything
    now_.to = s;
}

void Xenos::draw(const State& s, u32 first, u32 count) {
    target(s.to);
    ++draws_;
    mark(s.to.w == kDisplayW && s.to.scale == 1 ? kScreen : s.to.w < 640 ? kOther : s.dst == Factor::Zero && !s.under ? kSolid : kBlended);
    const bool all = !ready_;
    const bool other = all || kind(s) != kind(now_);
    if (other) {
        ++shaders_;
        xsdk_gpu_set_shaders(s.under ? &vertex_over_ : &vertex_, &pixel_[kind(s)]);
        xsdk_built_shader_set_literals(s.under ? &gs_over_vert : &gs_vert);
        xsdk_built_shader_set_literals(&program(kind(s)));
        const float scale = s.to.scale, to_clip[4] = {2 * scale / s.to.w, -2 * scale / s.to.h, -1, 1};
        // Where a pixel is in a copy of the target: a sample sits on a whole coordinate, a texel's middle half on.
        const float to_copy[4] = {scale / s.to.w, scale / s.to.h, 0.5f / s.to.w, 0.5f / s.to.h};
        xsdk_gpu_set_vertex_constants(GS_VERT_PUSH, to_clip, 1);
        static_assert(int{GS_VERT_PUSH} == int{GS_OVER_VERT_PUSH});
        if (s.under) xsdk_gpu_set_vertex_constants(GS_OVER_VERT_PUSH + 1, to_copy, 1);
        static_assert(int{GS_FRAG_PUSH} == int{GS_PLAIN_FRAG_PUSH} && int{GS_FRAG_PUSH} == int{GS_OVER_FRAG_PUSH});
        static_assert(int{GS_FRAG_PUSH} == int{GS_OPEN_FRAG_PUSH} && int{GS_FRAG_PUSH} == int{GS_PLAIN_OPEN_FRAG_PUSH});
        static_assert(int{GS_FRAG_PUSH} == int{GS_USUAL_FRAG_PUSH} && int{GS_FRAG_PUSH} == int{GS_MEAN_FRAG_PUSH});
        xsdk_gpu_set_pixel_constants(GS_FRAG_PUSH, reinterpret_cast<const float*>(&s.k), kConstants);
    } else if (!(s.k == now_.k)) {
        xsdk_gpu_set_pixel_constants(GS_FRAG_PUSH, reinterpret_cast<const float*>(&s.k), kConstants);
    }
    static_assert(int{GS_FRAG_SAMPLER_0_0} == int{GS_OVER_FRAG_SAMPLER_0_0} && int{GS_FRAG_SAMPLER_0_0} == int{GS_OPEN_FRAG_SAMPLER_0_0});
    static_assert(int{GS_FRAG_SAMPLER_0_0} == int{GS_USUAL_FRAG_SAMPLER_0_0} && int{GS_FRAG_SAMPLER_0_0} == int{GS_MEAN_FRAG_SAMPLER_0_0});
    if (s.under && (other || s.under != now_.under)) xsdk_gpu_set_texture(GS_OVER_FRAG_SAMPLER_0_1, &images_.at(s.under).texture, &samplers_[0]);
    if (s.under && !s.image && (other || now_.image || s.under != now_.under)) xsdk_gpu_set_texture(GS_OVER_FRAG_SAMPLER_0_0, &images_.at(s.under).texture, &samplers_[0]);
    if (s.image && (other || s.image != now_.image || s.wrap_u != now_.wrap_u || s.wrap_v != now_.wrap_v || s.linear != now_.linear))
        xsdk_gpu_set_texture(GS_FRAG_SAMPLER_0_0, &images_.at(s.image).texture, &samplers_[s.wrap_u | s.wrap_v << 1 | s.linear << 2]);
    if (all || depth_index(s) != depth_index(now_)) xsdk_gpu_set_depth_stencil(&depths_[depth_index(s)]);
    if (all || s.src != now_.src || s.dst != now_.dst || s.op != now_.op || s.mask != now_.mask) {
        XsdkBlend b;
        std::memset(&b, 0, sizeof b);
        b.color_source = factor(s.src);
        b.color_dest = factor(s.dst);
        b.color_op = s.op == Op::Add ? XSDK_BLEND_OP_ADD : s.op == Op::SrcMinusDst ? XSDK_BLEND_OP_SUBTRACT : XSDK_BLEND_OP_REVERSE_SUBTRACT;
        b.alpha_source = XSDK_BLEND_ONE;
        b.alpha_dest = XSDK_BLEND_ZERO;
        b.alpha_op = XSDK_BLEND_OP_ADD;
        b.write_mask = s.mask;  // the same bits
        XsdkBlendState state;
        xsdk_gpu_blend_state(&state, &b);
        xsdk_gpu_set_blend(&state);
    }
    if (all || s.constant != now_.constant) {
        const float c[4] = {s.constant, s.constant, s.constant, s.constant};
        xsdk_gpu_set_blend_constants(c);
    }
    if (all || s.x != now_.x || s.y != now_.y || s.w != now_.w || s.h != now_.h) xsdk_gpu_set_scissor(s.x, s.y, s.w, s.h);
    now_ = s;
    ready_ = true;
    // The block's vertices so far; no more, as in Xenia a page once the GPU's costs a fault to write to again.
    const u32 at = xsdk_gpu_address(const_cast<u32*>(ring_)) + block_ * kBlockVertices * kVertexBytes;
    const u32 corners = xsdk_gpu_address(reinterpret_cast<volatile u32*>(index_ring_)) + block_ * kBlockIndices * 2;
    if (new_vertices_ > vertices_) xsdk_gpu_invalidate(at + vertices_ * kVertexBytes, (new_vertices_ - vertices_) * kVertexBytes);
    if (new_indices_ > indices_) xsdk_gpu_invalidate(corners + indices_ * 2, (new_indices_ - indices_) * 2);
    if (all || new_vertices_ != vertices_) xsdk_gpu_set_vertices(0, at, new_vertices_ * kVertexBytes);
    vertices_ = new_vertices_;
    indices_ = new_indices_;
    xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, corners + first * 2, count, false);
}

void Xenos::copy_out(const Surface& from, const Image& to) {
    target(from);
    ++copies_;
    mark(kCopies);
    xsdk_gpu_resolve_texture(&images_.at(to.id).texture, 0);
    rest();
    ready_ = false;
}

void Xenos::show(const Surface& from, u32 y, bool last) {
    if (!y) {
        const u64 t0 = now_us();
        front_ = 0;
        if (!NT_SUCCESS(xsdk_present_begin(&front_, kTimeoutMs))) front_ = 0, ++timeouts_;
        waited_us_ += now_us() - t0;
    }
    if (!front_) return;
    target(from);
    mark(kScreen);
    xsdk_gpu_resolve(front_ + y * from.w * 4, from.w, from.h, 0xFF000000u);  // whole rows of its tiles before these
    rest();
    ready_ = false;
    if (!last) return;
    fence();
    xsdk_present_end();
}

std::string Xenos::report() {
    char line[160];
    std::snprintf(line, sizeof line, "waited %u ms for the GPU, %u MB of textures' memory, %u times full, %u timeouts", static_cast<unsigned>(waited_us_ / 1000),
                  static_cast<unsigned>(chunks_.size() * (kChunk >> 20)), no_memory_, timeouts_);
    waited_us_ = 0;
    timeouts_ = no_memory_ = 0;
    return line;
}

} // namespace p3fes360

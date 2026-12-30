#pragma once

#include "p3fes/ee_context.h"
#include "p3fes/ee_memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>

// What the game draws flat on the screen (RenderWare's Im2D: sprites, panels, letters) is stretched with the picture
// when that is wider than 4:3. A `Flat` in one of the game's drawing functions keeps the shape of what is drawn while it
// lives: SkyIm2DRender* move the corners by it.
namespace p3fes360 {
// How much narrower a thing has to be to look right, of the picture's shape (Machine::load_program's kAspect); 1 in 4:3.
inline float flat_narrower(const p3fes::EEContext& ctx) {
    const float shape = ctx.memory->read<float>(0x7CAD1Cu);
    return shape > 1.4f && shape < 3.0f ? (4.0f / 3.0f) / shape : 1.0f;
}

class Flat {
public:
    // A group, such as a panel at the edge of the screen: `at` stays where it is and the rest comes nearer to it.
    Flat(const p3fes::EEContext& ctx, float at) : was_(now_) {
        const float k = flat_narrower(ctx);
        now_ = {k, at * (1.0f - k)};
    }
    // One picture `w` wide at `x`, about its middle; one cut off by an edge of the screen still reaches that edge.
    Flat(const p3fes::EEContext& ctx, float x, float w) : was_(now_) {
        const float k = flat_narrower(ctx), side = w * (1.0f - k) * 0.5f, middle = x + w * 0.5f;
        if (k == 1.0f || (x <= 0.0f && x + w >= kWidth)) {  // a background covers the whole screen
            now_ = kNone;
            return;
        }
        const float right = std::clamp(x + w - kWidth, 0.0f, side), left = std::clamp(-x, 0.0f, side);
        now_ = {k, middle * (1.0f - k) + right - left};
    }
    // Inside another: as the game has it.
    Flat() : was_(now_) { now_ = kNone; }
    ~Flat() { now_ = was_; }
    Flat(const Flat&) = delete;
    Flat& operator=(const Flat&) = delete;

    static bool on() { return now_.k != 1.0f; }
    static float place(float x) { return x * now_.k + now_.b; }

private:
    static constexpr float kWidth = 640.0f;
    struct Move {
        float k, b;
    };
    static constexpr Move kNone{1.0f, 0.0f};
    static inline Move now_ = kNone;  // only the game's main thread draws
    Move was_;
};

// The picture sub_1140D0 is about to draw: $f13 its left edge, $a1 its width.
struct FlatPicture : Flat {
    explicit FlatPicture(const p3fes::EEContext& ctx)
        : Flat(ctx, std::bit_cast<float>(ctx.fpr[13]), static_cast<float>(static_cast<std::int32_t>(ctx.gpr[5].u32[0]))) {}
};

// The corners of one Im2D call (64 bytes each, x first), moved while the call copies them and then put back.
class FlatCorners {
public:
    FlatCorners(p3fes::EEContext& ctx, std::uint32_t verts, std::uint32_t n) : ctx_(ctx) {
        if (!Flat::on() || n > kMost) return;
        for (; n_ < n; ++n_) move(verts + 64u * n_);
    }
    FlatCorners(p3fes::EEContext& ctx, std::uint32_t a, std::uint32_t b, std::uint32_t c) : ctx_(ctx) {
        if (!Flat::on()) return;
        for (const std::uint32_t at : {a, b, c}) {
            if (std::find(at_.begin(), at_.begin() + n_, at) == at_.begin() + n_) {
                move(at);
                ++n_;
            }
        }
    }
    ~FlatCorners() {
        for (std::uint32_t i = 0; i < n_; ++i) ctx_.memory->write<std::uint32_t>(at_[i], x_[i]);
    }
    FlatCorners(const FlatCorners&) = delete;
    FlatCorners& operator=(const FlatCorners&) = delete;

private:
    static constexpr std::uint32_t kMost = 64;
    void move(std::uint32_t at) {
        at_[n_] = at;
        x_[n_] = ctx_.memory->read<std::uint32_t>(at);
        ctx_.memory->write<float>(at, Flat::place(std::bit_cast<float>(x_[n_])));
    }
    p3fes::EEContext& ctx_;
    std::uint32_t n_ = 0;
    std::array<std::uint32_t, kMost> at_, x_;
};

// The width of the 3D view in floating-point register `reg`, given for 4:3, as wide as the picture.
inline void flat_view(p3fes::EEContext& ctx, unsigned reg) {
    ctx.fpr[reg] = std::bit_cast<std::uint32_t>(std::bit_cast<float>(ctx.fpr[reg]) / flat_narrower(ctx));
}

// The faces across the screen in a battle: sub_4A9F20 (RenderWare's Rt2dDeviceSetMetric) is about to be told, in $f12 to
// $f15, which x, y, width and height fill the picture. They cross all of it, so the shape comes from less height, not width.
inline void flat_fill(p3fes::EEContext& ctx) {
    const float k = flat_narrower(ctx), y = std::bit_cast<float>(ctx.fpr[13]), h = std::bit_cast<float>(ctx.fpr[15]);
    if (k == 1.0f) return;
    ctx.fpr[13] = std::bit_cast<std::uint32_t>(y + h * (1.0f - k) * 0.5f);
    ctx.fpr[15] = std::bit_cast<std::uint32_t>(h * k);
}
} // namespace p3fes360

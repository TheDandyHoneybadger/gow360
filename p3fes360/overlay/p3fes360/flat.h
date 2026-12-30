#pragma once

#include "p3fes/ee_context.h"
#include "p3fes/ee_memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <initializer_list>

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
    Flat(const p3fes::EEContext& ctx, float at) : Flat(about(flat_narrower(ctx), at)) {}
    // One picture `w` wide at `x`, about its middle; one cut off by an edge of the screen still reaches that edge.
    Flat(const p3fes::EEContext& ctx, float x, float w) : Flat(picture(flat_narrower(ctx), x, w)) {}
    // Inside another: as the game has it.
    Flat() : Flat(kNone) {}
    // Windows and what is in them, anywhere on the screen: all comes nearer to its middle, but the ends of a wide picture
    // or band that reach an edge of the screen.
    static Flat screen(const p3fes::EEContext& ctx) {
        Move all = about(flat_narrower(ctx), kWidth * 0.5f);
        all.way = Way::Screen;
        return Flat(all);
    }
    // Pictures here and there, each about its own middle.
    static Flat each(const p3fes::EEContext& ctx) { return Flat(Move{flat_narrower(ctx), 0.0f, Way::Each}); }
    // A panel about its own middle, made of quads of 64-byte corners at `base` plus each of `quads`.
    static Flat panel(const p3fes::EEContext& ctx, std::uint32_t base, std::initializer_list<std::uint32_t> quads) {
        const float k = flat_narrower(ctx);
        if (k == 1.0f || !base) return Flat(kNone);
        Span all;
        for (const std::uint32_t quad : quads) {
            const Span one = span(ctx, base + quad);
            if (one.high > one.low) all.add(one.low), all.add(one.high);  // the rest is not in use
        }
        return Flat(all.high > all.low ? picture(k, all.low, all.high - all.low) : kNone);
    }
    // About the middle of a quad that tells where a thing is, such as that over an enemy.
    static Flat over(const p3fes::EEContext& ctx, std::uint32_t quad) {
        const float k = flat_narrower(ctx);
        if (k == 1.0f) return Flat(kNone);
        const Span s = span(ctx, quad);
        return Flat(about(k, (s.low + s.high) * 0.5f));
    }
    // One picture, which goes with the panel or window it is in.
    static Flat inside(const p3fes::EEContext& ctx, float x, float w) {
        const Move own = picture(flat_narrower(ctx), x, w);
        return Flat(on() && now_.way != Way::Each && own.k != 1.0f ? now_ : own);
    }
    // A line of text, or a number: `at` is what it is aligned by. In a panel it goes with that.
    static Flat text(const p3fes::EEContext& ctx, float at) { return Flat(on() ? now_ : about(flat_narrower(ctx), at)); }
    // All that one of the game's tasks draws, told by its function `update`.
    static Flat task(const p3fes::EEContext& ctx, std::uint32_t update) {
        switch (update) {
        case 0x3A84C0u:  // the dialogues: windows, names, words and choices
        case 0x1F07A0u: case 0x1F08C0u: case 0x1F0900u: case 0x1F0940u:  // what a battle brought
        case 0x2757A0u:  // a persona that grows
        case 0x25F4A0u:  // too many things to carry
        case 0x3A0220u:  // the card of a social link, turning
            return screen(ctx);
        case 0x18DE60u:  // the party at the right, outside battles
        case 0x188250u:  // the date in The Answer
            return Flat(ctx, kWidth);
        case 0x18E540u: return Flat(ctx, 0.0f);  // the name of the place, at the lower left
        case 0x187BE0u: return Flat(ctx, 585.0f);  // the moon that turns while loading
        case 0x1DCB60u:  // the signs over people
        case 0x116F80u: case 0x1193D0u:  // the marks at a good hit
            return each(ctx);
        default: return Flat(kNone);
        }
    }
    ~Flat() { now_ = was_; }
    Flat(const Flat&) = delete;
    Flat& operator=(const Flat&) = delete;

    static bool on() { return now_.k != 1.0f; }
    static float place(float x) { return x * now_.k + now_.b; }
    // The same of a corner of what goes from `low` to `high`.
    static float place(float x, float low, float high) {
        if (now_.way == Way::Each) {
            const Move own = picture(now_.k, low, high - low);
            return x * own.k + own.b;
        }
        return now_.way == Way::Screen && high - low >= kWidth * 0.5f && (x <= 0.0f || x >= kWidth) ? x : place(x);
    }

private:
    static constexpr float kWidth = 640.0f;
    struct Span {
        float low = 1e9f, high = -1e9f;
        void add(float x) { low = std::min(low, x), high = std::max(high, x); }
    };
    static Span span(const p3fes::EEContext& ctx, std::uint32_t quad) {
        Span s;
        for (std::uint32_t i = 0; i < 4; ++i) s.add(ctx.memory->read<float>(quad + 64u * i));
        return s;
    }
    enum class Way { All, Screen, Each };
    struct Move {
        float k, b;
        Way way;
    };
    static constexpr Move kNone{1.0f, 0.0f, Way::All};
    explicit Flat(const Move& move) : was_(now_) { now_ = move; }
    static Move about(float k, float at) { return {k, at * (1.0f - k), Way::All}; }
    static Move picture(float k, float x, float w) {
        if (k == 1.0f || (x <= 0.0f && x + w >= kWidth)) return kNone;  // a background covers the whole screen
        const float side = w * (1.0f - k) * 0.5f;
        const float right = std::clamp(x + w - kWidth, 0.0f, side), left = std::clamp(-x, 0.0f, side);
        return {k, (x + w * 0.5f) * (1.0f - k) + right - left, Way::All};
    }
    static inline Move now_ = kNone;  // only the game's main thread draws
    Move was_;
};

// The picture sub_1140D0 is about to draw: $f13 its left edge, $a1 its width.
inline Flat flat_picture(const p3fes::EEContext& ctx) {
    return Flat::inside(ctx, std::bit_cast<float>(ctx.fpr[13]), static_cast<float>(static_cast<std::int32_t>(ctx.gpr[5].u32[0])));
}

// A laid-out text (frFontDraw's $a0) where nobody said what it is aligned by: where its first line begins, in 1/16.
inline Flat flat_lines(const p3fes::EEContext& ctx, std::uint32_t text) {
    std::uint32_t line = 0;
    if (!Flat::on() && flat_narrower(ctx) != 1.0f && text) line = ctx.memory->read<std::uint32_t>(text + 44u);
    return Flat::text(ctx, line ? static_cast<float>(static_cast<std::int32_t>(ctx.memory->read<std::uint32_t>(line + 4u))) / 16.0f : 0.0f);
}

// The corners of one Im2D call (64 bytes each, x first), moved while the call copies them and then put back.
class FlatCorners {
public:
    FlatCorners(p3fes::EEContext& ctx, std::uint32_t verts, std::uint32_t n) : ctx_(ctx) {
        if (!Flat::on() || n > kMost) return;
        for (std::uint32_t i = 0; i < n; ++i) take(verts + 64u * i);
        move();
    }
    FlatCorners(p3fes::EEContext& ctx, std::uint32_t a, std::uint32_t b, std::uint32_t c) : ctx_(ctx) {
        if (!Flat::on()) return;
        for (const std::uint32_t at : {a, b, c}) {
            if (std::find(at_.begin(), at_.begin() + n_, at) == at_.begin() + n_) take(at);
        }
        move();
    }
    ~FlatCorners() {
        for (std::uint32_t i = 0; i < n_; ++i) ctx_.memory->write<std::uint32_t>(at_[i], x_[i]);
    }
    FlatCorners(const FlatCorners&) = delete;
    FlatCorners& operator=(const FlatCorners&) = delete;

private:
    static constexpr std::uint32_t kMost = 64;
    void take(std::uint32_t at) {
        at_[n_] = at;
        x_[n_++] = ctx_.memory->read<std::uint32_t>(at);
    }
    void move() {
        float low = 1e9f, high = -1e9f;
        for (std::uint32_t i = 0; i < n_; ++i) low = std::min(low, std::bit_cast<float>(x_[i])), high = std::max(high, std::bit_cast<float>(x_[i]));
        for (std::uint32_t i = 0; i < n_; ++i) ctx_.memory->write<float>(at_[i], Flat::place(std::bit_cast<float>(x_[i]), low, high));
    }
    p3fes::EEContext& ctx_;
    std::uint32_t n_ = 0;
    std::array<std::uint32_t, kMost> at_, x_;
};

// The four corners of a movie's picture (upper left, lower left, upper right, lower right), 640 wide, while the game's
// player draws them. The picture fills a wide screen from side to side in its own shape, and what does not fit is cut off
// above and below: 4% each of the films with black bars, 12.5% each of the few in 4:3. `whole`: it fits instead.
class FlatMovie {
public:
    FlatMovie(p3fes::EEContext& ctx, std::uint32_t verts) : ctx_(ctx), verts_(verts) {
        const float k = flat_narrower(ctx);
        for (std::uint32_t i = 0; i < 8; ++i) was_[i] = ctx.memory->read<std::uint32_t>(at(i));
        const float top = std::bit_cast<float>(was_[1]), tall = std::bit_cast<float>(was_[3]) - top;
        if (k == 1.0f || !(tall >= 1.0f && tall <= kTall)) return;
        const float less = whole ? kTall * k / tall : 1.0f;  // of the height that fills the width
        const float x = whole ? std::min(less, 1.0f) : 1.0f, y = x / k;
        for (std::uint32_t i = 0; i < 8; ++i) {
            const float middle = i & 1 ? top + tall * 0.5f : 320.0f;
            ctx.memory->write<float>(at(i), middle + (std::bit_cast<float>(was_[i]) - middle) * (i & 1 ? y : x));
        }
    }
    ~FlatMovie() {
        for (std::uint32_t i = 0; i < 8; ++i) ctx_.memory->write<std::uint32_t>(at(i), was_[i]);
    }
    FlatMovie(const FlatMovie&) = delete;
    FlatMovie& operator=(const FlatMovie&) = delete;

    static inline bool whole = false;

private:
    static constexpr float kTall = 448.0f;
    std::uint32_t at(std::uint32_t i) const { return verts_ + 64u * (i / 2) + 4u * (i & 1); }  // x and y in turn
    p3fes::EEContext& ctx_;
    std::uint32_t verts_;
    std::array<std::uint32_t, 8> was_;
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

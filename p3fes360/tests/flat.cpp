// overlay/p3fes360/flat.h: what is drawn flat keeps its shape on a wide picture, and the game's own numbers stay.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "p3fes360/flat.h"

#include <memory>

using namespace p3fes;
using p3fes360::Flat;

namespace {
struct Game {
    std::unique_ptr<EEMemory> memory = std::make_unique<EEMemory>();
    EEContext ctx;
    explicit Game(float shape) {
        ctx.memory = memory.get();
        memory->write<float>(0x7CAD1Cu, shape);
    }
};
} // namespace

TEST_CASE("nothing moves on a 4:3 picture, nor with nothing said") {
    Game g(4.0f / 3.0f);
    CHECK(!Flat::on());
    const Flat panel(g.ctx, 640.0f);
    CHECK(!Flat::on());
    const Flat picture(g.ctx, 100.0f, 200.0f);
    CHECK(!Flat::on());
    g.ctx.fpr[0] = std::bit_cast<u32>(0.5f);
    p3fes360::flat_view(g.ctx, 0);
    CHECK(std::bit_cast<float>(g.ctx.fpr[0]) == 0.5f);
}

TEST_CASE("a panel comes nearer to the edge it is at, a picture to its middle") {
    Game g(16.0f / 9.0f);
    {
        const Flat panel(g.ctx, 640.0f);
        CHECK(Flat::place(640.0f) == doctest::Approx(640.0f));
        CHECK(Flat::place(476.0f) == doctest::Approx(517.0f));
        {
            const Flat as_it_is;
            CHECK(!Flat::on());
        }
        CHECK(Flat::on());
    }
    CHECK(!Flat::on());
    {
        const Flat picture(g.ctx, 100.0f, 200.0f);
        CHECK(Flat::place(100.0f) == doctest::Approx(125.0f));
        CHECK(Flat::place(300.0f) == doctest::Approx(275.0f));
    }
    {
        const Flat cut_off(g.ctx, 500.0f, 160.0f);  // 20 beyond the edge: as far as it is out, up to the edge
        CHECK(Flat::place(660.0f) == doctest::Approx(660.0f));
        CHECK(Flat::place(500.0f) == doctest::Approx(540.0f));
    }
    {
        const Flat cut_off(g.ctx, -100.0f, 200.0f);
        CHECK(Flat::place(-100.0f) == doctest::Approx(-100.0f));
        CHECK(Flat::place(100.0f) == doctest::Approx(50.0f));
    }
    const Flat background(g.ctx, 0.0f, 640.0f);
    CHECK(!Flat::on());
}

TEST_CASE("the corners are moved while a call copies them, and are then the game's again") {
    Game g(16.0f / 9.0f);
    constexpr u32 at = 0x100000u;
    for (u32 i = 0; i < 4; ++i) g.memory->write<float>(at + 64 * i, 100.0f + 10.0f * static_cast<float>(i));
    const Flat panel(g.ctx, 0.0f);
    {
        const p3fes360::FlatCorners strip(g.ctx, at, 4u);
        for (u32 i = 0; i < 4; ++i) CHECK(g.memory->read<float>(at + 64 * i) == doctest::Approx(75.0f + 7.5f * static_cast<float>(i)));
    }
    {
        const p3fes360::FlatCorners triangle(g.ctx, at, at + 128, at);  // one corner twice moves once
        CHECK(g.memory->read<float>(at) == doctest::Approx(75.0f));
        CHECK(g.memory->read<float>(at + 64) == 110.0f);
        CHECK(g.memory->read<float>(at + 128) == doctest::Approx(90.0f));
    }
    for (u32 i = 0; i < 4; ++i) CHECK(g.memory->read<float>(at + 64 * i) == 100.0f + 10.0f * static_cast<float>(i));
    g.ctx.fpr[0] = std::bit_cast<u32>(2.0f / 3.0f);  // Shuffle Time's view
    p3fes360::flat_view(g.ctx, 0);
    CHECK(std::bit_cast<float>(g.ctx.fpr[0]) == doctest::Approx(8.0f / 9.0f));
    g.ctx.fpr[13] = 0, g.ctx.fpr[15] = std::bit_cast<u32>(448.0f);  // the faces across the screen
    p3fes360::flat_fill(g.ctx);
    CHECK(std::bit_cast<float>(g.ctx.fpr[13]) == doctest::Approx(56.0f));
    CHECK(std::bit_cast<float>(g.ctx.fpr[15]) == doctest::Approx(336.0f));
}

TEST_CASE("windows come nearer to the middle, and only what crosses the screen still reaches its edges") {
    Game g(16.0f / 9.0f);
    constexpr u32 at = 0x100000u;
    const auto quad = [&](u32 where, float x, float w) {
        for (u32 i = 0; i < 4; ++i) g.memory->write<float>(where + 64 * i, i & 1 ? x + w : x);
    };
    struct Ends {
        float left, right;
    };
    const auto drawn = [&](float x, float w) {
        quad(at, x, w);
        const p3fes360::FlatCorners corners(g.ctx, at, 4u);
        return Ends{g.memory->read<float>(at), g.memory->read<float>(at + 64)};
    };
    const auto is = [](Ends e, float left, float right) { return e.left == doctest::Approx(left) && e.right == doctest::Approx(right); };
    {
        const Flat dialogue = Flat::task(g.ctx, 0x3A84C0u);
        CHECK(is(drawn(0.0f, 640.0f), 0.0f, 640.0f));
        CHECK(is(drawn(0.0f, 400.0f), 0.0f, 380.0f));  // a band from the left edge
        CHECK(is(drawn(0.0f, 100.0f), 80.0f, 155.0f));
        CHECK(is(drawn(120.0f, 400.0f), 170.0f, 470.0f));
        const Flat words = Flat::text(g.ctx, 100.0f);  // go with the window
        CHECK(is(drawn(120.0f, 400.0f), 170.0f, 470.0f));
        const Flat face = Flat::inside(g.ctx, 40.0f, 80.0f);
        CHECK(is(drawn(40.0f, 80.0f), 110.0f, 170.0f));
        const Flat behind = Flat::inside(g.ctx, 0.0f, 640.0f);
        CHECK(!Flat::on());
    }
    {
        const Flat marks = Flat::task(g.ctx, 0x1DCB60u);
        CHECK(is(drawn(100.0f, 40.0f), 105.0f, 135.0f));
        CHECK(is(drawn(500.0f, 40.0f), 505.0f, 535.0f));
        CHECK(is(drawn(0.0f, 640.0f), 0.0f, 640.0f));
    }
    {
        const Flat other = Flat::task(g.ctx, 0x123456u);
        CHECK(!Flat::on());
        const Flat words = Flat::text(g.ctx, 100.0f);
        CHECK(is(drawn(100.0f, 40.0f), 100.0f, 130.0f));
        CHECK(is(drawn(60.0f, 80.0f), 70.0f, 130.0f));  // aligned about its middle
    }
    constexpr u32 work = 0x200000u;
    quad(work + 16, 200.0f, 100.0f), quad(work + 272, 300.0f, 100.0f);
    {
        const Flat panel = Flat::panel(g.ctx, work, {16u, 272u, 528u});  // the third is not in use
        CHECK(is(drawn(200.0f, 200.0f), 225.0f, 375.0f));
    }
    {
        const Flat unit = Flat::over(g.ctx, work + 16);
        CHECK(is(drawn(250.0f, 40.0f), 250.0f, 280.0f));
    }
    CHECK(!Flat::on());
    // a text the game laid out by itself: by where its first line begins
    constexpr u32 text = 0x300000u, line = 0x300100u;
    g.memory->write<u32>(text + 44, line), g.memory->write<u32>(line + 4, 100 * 16);
    const Flat words = p3fes360::flat_lines(g.ctx, text);
    CHECK(is(drawn(100.0f, 40.0f), 100.0f, 130.0f));
}

TEST_CASE("a movie fills the wide picture in its own shape, or is seen whole") {
    constexpr u32 at = 0x100000u;
    struct Seen {
        float x, y, w, h;
    };
    const auto show = [](float shape, float top, float bottom) {
        Game g(shape);
        const float corners[4][2] = {{0, top}, {0, bottom}, {640, top}, {640, bottom}};
        for (u32 i = 0; i < 8; ++i) g.memory->write<float>(at + 64 * (i / 2) + 4 * (i & 1), corners[i / 2][i & 1]);
        const auto read = [&](u32 i) { return g.memory->read<float>(at + 64 * (i / 2) + 4 * (i & 1)); };
        Seen seen;
        {
            const p3fes360::FlatMovie movie(g.ctx, at);
            seen = {read(0), read(1), read(6) - read(0), read(7) - read(1)};
            CHECK((read(2) == read(0) && read(3) == read(7) && read(4) == read(6) && read(5) == read(1)));
        }
        for (u32 i = 0; i < 8; ++i) CHECK(read(i) == corners[i / 2][i & 1]);
        return seen;
    };
    const auto shape = [](const Seen& s, float screen) { return s.w / 640.0f * screen / (s.h / 448.0f); };
    for (const float top : {40.0f, 0.0f}) {
        const float bottom = 448.0f - top, own = (4.0f / 3.0f) * 448.0f / (bottom - top);
        const Seen narrow = show(4.0f / 3.0f, top, bottom);
        CHECK((narrow.x == 0.0f && narrow.y == top && narrow.w == 640.0f && narrow.h == bottom - top));
        const Seen full = show(16.0f / 9.0f, top, bottom);
        CHECK((full.x == 0.0f && full.w == 640.0f && full.y < 0.0f));
        CHECK(shape(full, 16.0f / 9.0f) == doctest::Approx(own));
        CHECK(full.y + full.h * 0.5f == doctest::Approx(224.0f));
        p3fes360::FlatMovie::whole = true;
        const Seen whole = show(16.0f / 9.0f, top, bottom);
        p3fes360::FlatMovie::whole = false;
        CHECK((whole.x > 0.0f && whole.h == doctest::Approx(448.0f)));
        CHECK(shape(whole, 16.0f / 9.0f) == doctest::Approx(own));
    }
}

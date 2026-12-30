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

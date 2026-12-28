// Primitives gathered by state and drawn by several threads (overlay/p3fes360/draws.h) against the same ones drawn one
// by one as they come: random streams of registers, vertices, transfers and CLUT loads must leave the same memory.
#include "p3fes/gs/gs_core.h"
#include "p3fes360/draws.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>

using namespace p3fes;
using namespace p3fes::gs;

namespace {

struct Two {
    std::unique_ptr<GsCore> one = std::make_unique<GsCore>(), many = std::make_unique<GsCore>();
    void reg(u32 r, u64 v) {
        one->write_reg(r, v);
        many->write_reg(r, v);
    }
};

struct Rng {
    std::mt19937_64 g;
    u32 below(u32 n) { return static_cast<u32>(g() % n); }
    bool chance(u32 percent) { return below(100) < percent; }
    u32 pick(std::initializer_list<u32> l) { return *(l.begin() + below(static_cast<u32>(l.size()))); }
};

u32 bits_of(float f) {
    u32 u;
    std::memcpy(&u, &f, 4);
    return u;
}

// A state like the game's (big buffers apart from each other), or one where anything may overlap anything.
void state(Two& t, Rng& r, bool tidy) {
    const u32 tpsm = tidy ? r.pick({0x00, 0x13, 0x14, 0x02}) : r.pick({0, 1, 2, 0xA, 0x13, 0x14, 0x1B, 0x24, 0x2C, 0x30, 0x31, 0x32, 0x3A});
    const u32 fbp = tidy ? r.pick({0, 70}) : r.below(400), zbp = tidy ? 140 : r.below(400), tbp = tidy ? 7000 + r.below(500) : r.below(0x4000);
    const u32 fpsm = tidy ? r.pick({0, 0, 1, 2}) : r.pick({0, 1, 2, 0xA, 0x30, 0x31, 0x32, 0x3A, 0x1B, 0x24});
    if (r.chance(60)) t.reg(0x4C, fbp | (u64{tidy ? 10 : 1 + r.below(10)} << 16) | (u64{fpsm} << 24) | (r.chance(20) ? u64{r.below(~0u)} << 32 : 0));
    if (r.chance(40)) t.reg(0x4E, zbp | (u64{r.pick({0, 1, 2, 0xA})} << 24) | (u64{r.below(2)} << 32));
    if (r.chance(60)) t.reg(0x06, tbp | (u64{1 + r.below(8)} << 14) | (u64{tpsm} << 20) | (u64{3 + r.below(6)} << 26) | (u64{3 + r.below(6)} << 30) |
                                  (u64{r.below(2)} << 34) | (u64{r.below(4)} << 35) | (u64{r.below(0x4000)} << 37) | (u64{r.pick({0, 2, 0xA})} << 51) |
                                  (u64{r.below(16)} << 56) | (u64{r.below(6)} << 61));
    if (r.chance(30)) t.reg(0x14, (u64{r.below(2)} * 0x20) | (u64{r.below(2)} << 6) | (tidy || r.chance(70) ? 0 : u64{r.below(7)} << 2));
    if (r.chance(30)) t.reg(0x08, r.below(4) | (r.below(4) << 2) | (u64{r.below(1024)} << 4) | (u64{r.below(1024)} << 14) | (u64{r.below(1024)} << 24) | (u64{r.below(1024)} << 34));
    if (r.chance(40)) t.reg(0x42, r.below(3) | (r.below(3) << 2) | (r.below(3) << 4) | (r.below(3) << 6) | (u64{r.below(256)} << 32));
    if (r.chance(40)) t.reg(0x47, r.below(2) | (r.below(8) << 1) | (r.below(256) << 4) | (r.below(4) << 12) | (r.below(2) << 14) | (r.below(2) << 15) | (1u << 16) | (r.below(4) << 17));
    if (r.chance(20)) t.reg(0x40, r.below(40) | (u64{200 + r.below(500)} << 16) | (u64{r.below(40)} << 32) | (u64{150 + r.below(300)} << 48));
    if (r.chance(10)) t.reg(0x45, r.below(2));
    if (r.chance(10)) t.reg(0x46, r.below(2));
    if (r.chance(10)) t.reg(0x22, r.below(4));
    if (r.chance(10)) t.reg(0x18, r.below(2000) | (u64{r.below(2000)} << 32));
}

void primitives(Two& t, Rng& r) {
    t.reg(0x00, r.pick({0, 1, 2, 3, 4, 4, 5, 5, 6, 6}) | (r.below(64) << 3) | (r.below(2) << 8));
    const u32 span = r.pick({30, 200, 640}) * 16, n = 3 + r.below(40);
    for (u32 i = 0; i < n; ++i) {
        const float q = 0.3f + static_cast<float>(r.below(1000)) / 300.0f;
        t.reg(0x01, u64{r.below(~0u)} | (u64{bits_of(q)} << 32));
        t.reg(0x02, bits_of(static_cast<float>(r.below(3000)) / 1000.0f * q) | (u64{bits_of(static_cast<float>(r.below(3000)) / 1000.0f * q)} << 32));
        t.reg(0x03, r.below(0x4000) | (u64{r.below(0x4000)} << 16));
        t.reg(0x05, (r.below(span) & 0xFFFF) | ((r.below(span) & 0xFFFF) << 16) | (u64{r.below(70000)} << 32));
        if (r.chance(5)) t.reg(0x00, t.one->regs().prim);  // the same again, as the game's 2D packets do
    }
}

void transfer(Two& t, Rng& r) {
    const u32 kind = r.below(2) * 2;  // host to local, local to local
    t.reg(0x50, r.below(0x4000) | (u64{4} << 16) | (u64{r.below(0x4000)} << 32) | (u64{4} << 48));
    t.reg(0x51, 0);
    t.reg(0x52, 64 | (u64{16} << 32));
    t.reg(0x53, kind);
    if (kind) return;
    u128 q[64];
    for (u128& x : q) x.u64[0] = r.g(), x.u64[1] = r.g();
    for (int i = 0; i < 4; ++i) {
        t.one->write_image(q);
        t.many->write_image(q);
    }
}

// Drawing as the game's: small textured and shaded triangles in strips, then blended sprites over the screen.
void measure() {
    auto scene = [](GsCore& g, bool gather) {
        Rng r{std::mt19937_64(5)};
        const p3fes360::GatherDraws on(gather ? &g : nullptr);
        for (u32 object = 0; object < 60; ++object) {
            const u32 tbp = 9000 + object * 64;
            g.write_reg(0x06, tbp | (u64{2} << 14) | (u64{0x13} << 20) | (u64{7} << 26) | (u64{7} << 30) | (u64{1} << 34) | (u64{8000} << 37));
            g.write_reg(0x14, 0x60);
            g.write_reg(0x47, (1u << 16) | (2u << 17));
            const u32 x = r.below(560), y = r.below(380);
            for (u32 strip = 0; strip < 12; ++strip) {
                g.write_reg(0x00, 4 | 8 | 16);
                for (u32 i = 0; i < 24; ++i) {
                    g.write_reg(0x01, r.below(~0u) | (u64{0x3F800000} << 32));
                    g.write_reg(0x02, bits_of(static_cast<float>(i) / 24) | (u64{bits_of(static_cast<float>(strip) / 12)} << 32));
                    g.write_reg(0x05, ((x + i * 4) * 16) | (((y + strip * 5 + (i & 1) * 6) * 16) << 16) | (u64{r.below(60000)} << 32));
                }
            }
        }
        g.write_reg(0x42, 0x44);
        for (int layer = 0; layer < 3; ++layer) {
            g.write_reg(0x00, 6 | 16 | 64 | 256);
            g.write_reg(0x01, 0x40808080);
            g.write_reg(0x03, 0);
            g.write_reg(0x05, 0);
            g.write_reg(0x03, 2040 | (u64{2040} << 16));
            g.write_reg(0x05, (640 * 16) | ((448 * 16) << 16));
        }
    };
    for (int helpers = -1; helpers <= 3; ++helpers) {
        p3fes360::raster_helpers(helpers < 0 ? 0 : static_cast<unsigned>(helpers));
        auto g = std::make_unique<GsCore>();
        g->write_reg(0x40, (u64{639} << 16) | (u64{447} << 48));
        g->write_reg(0x4C, u64{10} << 16);
        g->write_reg(0x4E, 150);
        g->write_reg(0x1A, 1);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 10; ++i) scene(*g, helpers >= 0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 10;
        std::printf("%s: %.1f ms a picture\n", helpers < 0 ? "one by one" : ("gathered, " + std::to_string(helpers) + " helpers").c_str(), ms);
    }
    p3fes360::raster_helpers(0);
}

} // namespace

int main(int argc, char**) {
    if (argc > 1) return measure(), 0;
    u64 pixels = 0;
    unsigned streams = 0;
    for (unsigned helpers : {0u, 1u, 2u, 3u}) {
        p3fes360::raster_helpers(helpers);
        for (u64 seed = 1; seed <= 8; ++seed, ++streams) {
            Rng r{std::mt19937_64(seed * 10 + helpers)};
            Two t;
            for (u32 i = 0; i < kVramBytes; i += 8) {
                const u64 v = r.g();
                std::memcpy(t.one->mem().data() + i, &v, 8);
                std::memcpy(t.many->mem().data() + i, &v, 8);
            }
            t.reg(0x40, (u64{639} << 16) | (u64{447} << 48));
            t.reg(0x4C, u64{10} << 16);
            t.reg(0x1A, 1);
            for (int batch = 0; batch < 8; ++batch) {
                {
                    const p3fes360::GatherDraws gather(t.many.get());
                    for (int i = 0; i < 6; ++i) {
                        if (r.chance(70)) state(t, r, seed % 3 != 0);
                        primitives(t, r);
                        if (r.chance(15)) transfer(t, r);
                    }
                }
                if (std::memcmp(t.one->mem().data(), t.many->mem().data(), kVramBytes) || t.one->clut() != t.many->clut() ||
                    t.one->stats().pixels_written != t.many->stats().pixels_written) {
                    std::printf("FAIL: %u helpers, seed %llu, batch %d\n", helpers, static_cast<unsigned long long>(seed), batch);
                    std::exit(1);
                }
            }
            pixels += t.one->stats().pixels_written;
        }
    }
    p3fes360::raster_helpers(0);
    std::printf("%u streams, %llu pixels: identical\n", streams, static_cast<unsigned long long>(pixels));
}

// The GS drawn through a GPU's operations (host/gpu, on its model in C++) against the software GS: scenes made of the
// states the game uses must come out nearly the same. Exact they cannot be: the GPU blends in its own precision.
#include "gpu/model.h"
#include "gpu/renderer.h"
#include "p3fes/gs/gs_core.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>

using namespace p3fes;
using namespace p3fes::gs;
using p3fes360::gpu::Model;
using p3fes360::gpu::Renderer;
using p3fes360::gpu::Surface;

namespace {

u32 bits_of(float f) {
    u32 u;
    std::memcpy(&u, &f, 4);
    return u;
}

struct Rng {
    std::mt19937_64 g;
    u32 below(u32 n) { return static_cast<u32>(g() % n); }
    bool chance(u32 percent) { return below(100) < percent; }
    float unit() { return static_cast<float>(below(10000)) / 10000.0f; }
    u32 pick(std::initializer_list<u32> l) { return *(l.begin() + below(static_cast<u32>(l.size()))); }
};

u32 g_scale = 1;  // the renderers' made from here on
u32 g_part = 0, g_parts = 1, g_scene = 0;  // of the scenes, every g_parts-th from g_part: slow ones side by side
bool mine() { return g_scene++ % g_parts == g_part; }

struct Both {
    std::unique_ptr<GsCore> soft = std::make_unique<GsCore>(), core = std::make_unique<GsCore>();
    std::unique_ptr<Model> gpu = std::make_unique<Model>();
    std::string said;
    std::unique_ptr<Renderer> r = std::make_unique<Renderer>(*core, *gpu, [this](const std::string& s) { said += s + "\n"; }, false, 4u << 20, g_scale);

    void reg(u32 n, u64 v) {
        soft->write_reg(n, v);
        core->write_reg(n, v);
    }
    void frame(u32 fbp, u32 fbw, u32 psm, u32 w, u32 h, u32 mask = 0) {
        reg(0x4C, fbp | u64{fbw} << 16 | u64{psm} << 24 | u64{mask} << 32);
        reg(0x40, u64{w - 1} << 16 | u64{h - 1} << 48);
    }
    void tex0(u32 tbp, u32 tbw, u32 psm, u32 tw, u32 th, u32 tfx = 0, u32 tcc = 1, u32 cbp = 0x3F00, u32 cpsm = 0, u32 csa = 0) {
        reg(0x06, tbp | u64{tbw} << 14 | u64{psm} << 20 | u64{tw} << 26 | u64{th} << 30 | u64{tcc} << 34 | u64{tfx} << 35 | u64{cbp} << 37 | u64{cpsm} << 51 | u64{csa} << 56 | u64{1} << 61);
    }
    // Smooth pictures: a texel off, or a palette not seen, moves them far more than rounding.
    template <class F>
    void upload(u32 bp, u32 bw, u32 psm, u32 x, u32 y, u32 w, u32 h, F&& texel) {
        const u32 bits = (psm & 0xF) == 2 || (psm & 0xF) == 0xA ? 16 : psm == 0x13 ? 8 : psm == 0x14 ? 4 : 32;
        reg(0x50, u64{bp} << 32 | u64{bw} << 48 | u64{psm} << 56);
        reg(0x51, u64{x} << 32 | u64{y} << 48);
        reg(0x52, w | u64{h} << 32);
        reg(0x53, 0);
        std::vector<u128> q((w * h * bits + 127) / 128);
        for (u32 i = 0; i < w * h; ++i) {
            const u64 v = texel(i % w, i / w);
            const u32 at = i * bits;
            q[at / 128].u64[at / 64 % 2] |= (bits == 32 ? v & 0xFFFFFFFF : v & ((1u << bits) - 1)) << at % 64;
        }
        soft->write_image(q);
        core->write_image(q);
    }
    void vertex(float x, float y, u32 z, u32 colour, float s, float t, float q, u32 fog, bool last = true) {
        reg(0x01, colour | u64{bits_of(q)} << 32);
        reg(0x02, bits_of(s * q) | u64{bits_of(t * q)} << 32);
        reg(0x0A, u64{fog} << 56);
        const auto fixed = [](float v) { return static_cast<u32>(std::lround(v * 16)) + 1600 * 16; };
        reg(last ? 0x05 : 0x0D, fixed(x) | u64{fixed(y)} << 16 | u64{z} << 32);
    }
};

struct Off {
    double mean = 0;     // of a channel, in 255ths
    double far = 0;      // percent of the pixels with a channel off by more than 24
};

int failures = 0;

Off compare(Both& b, u32 fbp, u32 fbw, u32 psm, u32 w, u32 h, bool alpha) {
    const Surface at = b.r->surface(fbp);
    if (!at.w) {
        std::printf("FAIL: no surface at %u\n", unsigned(fbp));
        std::exit(1);
    }
    Off o;
    u64 total = 0, far = 0;
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            u32 want = b.soft->mem().read(psm, fbp * 32, fbw, x, y);
            if (psm) want = (want & 31) << 3 | (want >> 5 & 31) << 11 | (want >> 10 & 31) << 19 | (want >> 15) << 31;
            const u32 got = b.gpu->pixel(at, x * at.scale, y * at.scale);
            u32 most = 0;
            for (u32 c = 0; c < (alpha ? 4u : 3u); ++c) {
                s32 p = static_cast<s32>(want >> (8 * c) & 255), q = static_cast<s32>(got >> (8 * c) & 255);
                if (c == 3) p = std::min(p * 255 / 128, 255);
                else if (psm) q &= 0xF8;
                const u32 d = static_cast<u32>(std::abs(p - q));
                total += d;
                most = std::max(most, d);
            }
            far += most > 24;
        }
    }
    o.mean = static_cast<double>(total) / (w * h * (alpha ? 4 : 3));
    o.far = 100.0 * static_cast<double>(far) / (w * h);
    return o;
}

void check(const char* what, const Off& o, double mean, double far) {
    const bool ok = o.mean <= mean && o.far <= far;
    std::printf("%s %ux %-40s mean %.3f (%.2f allowed), far off %.3f%% (%.2f)\n", ok ? "ok  " : "FAIL", unsigned(g_scale), what, o.mean, mean, o.far, far);
    failures += !ok;
}

u32 smooth(u32 x, u32 y, u32 n, u32 w, u32 h) {
    const auto wave = [](double v) { return static_cast<u32>(127.5 + 127.4 * std::sin(v * 6.2831853)); };
    const double u = static_cast<double>(x) / w, v = static_cast<double>(y) / h;
    return wave(u + n * 0.13) | wave(v * 2 + n * 0.31) << 8 | wave(u + v + n * 0.57) << 16 | (wave(v + u * 2) / 2 + 1) << 24;
}

// The scene all start from: the game's registers and its memory laid out.
void start(Both& b) {
    b.reg(0x1A, 1);
    b.reg(0x46, 1);
    b.reg(0x18, 1600 * 16 | u64{1600 * 16} << 32);
    b.reg(0x3B, 0x80 | u64{0x80} << 32);
    b.reg(0x4E, 280 | u64{0xA} << 24);
    b.reg(0x47, 1u << 16 | 1u << 17);
    b.reg(0x42, 0x44);
    b.reg(0x14, 0x60);
    b.reg(0x08, 0);
    for (u32 n = 0; n < 4; ++n) {  // palettes: CSM1's order for 256 entries
        b.upload(0x3F00 + n * 8, 1, 0, 0, 0, 16, 16, [n](u32 x, u32 y) {
            const u32 i = x + y * 16, j = (i & ~0x18u) | (i & 8) << 1 | (i & 16) >> 1;
            return smooth(j, j / 2, n, 256, 256);
        });
    }
    for (u32 n = 0; n < 8; ++n) {
        const u32 bp = 11264 + n * 256;
        if (n % 4 == 0) b.upload(bp, 2, 0, 0, 0, 128, 64, [n](u32 x, u32 y) { return smooth(x, y, n, 128, 64); });
        if (n % 4 == 1) b.upload(bp, 2, 0x13, 0, 0, 128, 128, [](u32 x, u32 y) { return static_cast<u32>(127 + 120 * std::sin(x * 0.049) * std::cos(y * 0.049)); });
        if (n % 4 == 2) b.upload(bp, 2, 0x14, 0, 0, 128, 128, [](u32 x, u32 y) { return (x / 9 + y / 11) % 16; });
        if (n % 4 == 3) b.upload(bp, 2, 0xA, 0, 0, 128, 128, [](u32 x, u32 y) { return (x / 4) | (y / 4) << 5 | ((x + y) / 8) << 10 | (x / 16 % 2) << 15; });
    }
    b.frame(0, 10, 0, 640, 448);
    b.reg(0x47, 1u << 16 | 1u << 17);  // clear, colour and depth
    b.reg(0x00, 6);
    b.vertex(0, 0, 0, 0x80402010, 0, 0, 1, 0);
    b.vertex(640, 448, 0, 0x80402010, 0, 0, 1, 0);
    b.reg(0x47, 1u << 16 | 2u << 17);
}

void some_texture(Both& b, Rng& r, bool highlights) {
    const u32 n = r.below(8), k = n % 4;
    b.tex0(11264 + n * 256, 2, k == 0 ? 0 : k == 1 ? 0x13 : k == 2 ? 0x14 : 0xA, 7, k == 0 ? 6 : 7, highlights ? r.pick({0, 0, 0, 0, 1, 2, 3}) : 0, r.chance(85), 0x3F00 + r.below(4) * 8, 0, k == 2 ? r.below(4) : 0);
    b.reg(0x14, r.chance(75) ? 0x60 : 0);
    const u32 mode = r.pick({0, 0, 1, 2});
    b.reg(0x08, mode | mode << 2 | u64{16} << 4 | u64{79} << 14 | u64{8} << 24 | u64{47} << 34);
}

// Objects of small triangles, as the game's.
void objects(Both& b, Rng& r, u32 n, bool blends, bool tests, u32 w = 640, u32 h = 448, bool depth = true) {
    for (u32 o = 0; o < n; ++o) {
        const bool textured = r.chance(80), fog = r.chance(30), blend = blends && r.chance(60);
        some_texture(b, r, depth);
        if (blend) b.reg(0x42, r.pick({0x44, 0x44, 0x48, 0x42, 0x58, 0x54, 0x52, 0x64, 0x68, 0x6A, 0x46, 0x09}) | u64{r.pick({0x20, 0x40, 0x80})} << 32);
        const u32 test = tests ? r.pick({0, 0, 1 | 5 << 1 | 0x40 << 4 | 1 << 12, 1 | 6 << 1 | 0x50 << 4, 1 | 1 << 12, 1 | 5 << 1 | 0x30 << 4 | 3 << 12, 1 | 2 << 1 | 0x60 << 4 | 2 << 12, 1 | 7 << 1}) : 0;
        b.reg(0x47, test | 1u << 16 | (depth && r.chance(70) ? 2u : 1u) << 17);
        b.reg(0x3D, r.below(0x1000000));
        const float x = r.unit() * w - 40, y = r.unit() * h - 40, step = 6 + r.unit() * 30, z = 1000 + r.unit() * 60000, tilt = r.unit() * 40 - 20;
        const u32 a = r.pick({0x80, 0x80, 0x40, 0x60, 0x78});
        const float q0 = 0.5f + r.unit(), dq = r.unit() * 0.02f;
        for (u32 row = 0; row < 4; ++row) {
            b.reg(0x00, 4 | (r.chance(80) ? 8 : 0) | (textured ? 16 : 0) | (fog ? 32 : 0) | (blend ? 64 : 0));
            for (u32 i = 0; i < 12; ++i) {
                const float px = x + step * (i / 2), py = y + step * (row + i % 2) + i;
                const u32 colour = (100 + (i * 9)) | (60 + row * 40) << 8 | (200 - i * 11) << 16 | a << 24;
                b.vertex(px, py, static_cast<u32>(std::max(z + tilt * static_cast<float>(i), 0.0f)), colour, 0.11f * i, 0.17f * (row + i % 2) + 0.03f, q0 + dq * i, 40 + i * 18);
            }
        }
    }
    b.reg(0x47, 1u << 16 | 1u << 17);
    b.reg(0x42, 0x44);
}

void sprite(Both& b, u32 attributes, float x0, float y0, float x1, float y1, u32 z, u32 colour, float s0 = 0, float t0 = 0, float s1 = 1, float t1 = 1) {
    b.reg(0x00, 6 | attributes);
    b.vertex(x0, y0, z, colour, s0, t0, 1, 255);
    b.vertex(x1, y1, z, colour, s1, t1, 1, 255);
}

} // namespace

void scenes() {
    // Each blend by itself, over a background of every colour and alpha.
    for (const u32 abcd : {0x44u, 0x48u, 0x42u, 0x58u, 0x54u, 0x52u, 0x64u, 0x68u, 0x6Au, 0x24u, 0x46u, 0x09u, 0x11u, 0x81u}) {
        if (!mine()) continue;
        Both b;
        start(b);
        b.tex0(11264, 2, 0, 7, 6, 1);
        sprite(b, 16, 0, 0, 640, 448, 0, 0x80808080);
        b.reg(0x42, abcd | u64{0x30} << 32);
        b.tex0(11264 + 4 * 256, 2, 0, 7, 6);
        sprite(b, 16 | 64, 20, 20, 600, 400, 0, 0x80A08060);
        char name[32];
        std::snprintf(name, sizeof name, "blend %02X", unsigned(abcd));
        check(name, compare(b, 0, 10, 0, 640, 448, true), abcd == 0x24 ? 6 : 1.3, abcd == 0x24 ? 30 : 0);  // 24: Cs * (1 + FIX) - Cd * FIX, cut at 1 before the difference
    }
    for (u32 seed = 1; seed <= 3; ++seed) {
        if (!mine()) continue;
        Both b;
        Rng r{std::mt19937_64(seed)};
        start(b);
        objects(b, r, 60, false, false);
        check("objects, no blending", compare(b, 0, 10, 0, 640, 448, false), 1.2, 0.6);
        objects(b, r, 40, true, false);
        check("... and blended ones", compare(b, 0, 10, 0, 640, 448, false), 2.2, 1.6);
    }
    if (mine()) {
        // An object tested by alpha and blended goes in two passes, not triangle by triangle: more may differ.
        Both b;
        Rng r{std::mt19937_64(11)};
        start(b);
        objects(b, r, 80, false, true);
        check("alpha tests", compare(b, 0, 10, 0, 640, 448, false), 2.0, 1.6);
    }
    if (mine()) {
        // Pictures at their own size, nearest texels: each on its own pixel.
        Both b;
        start(b);
        b.upload(0x2C00, 8, 0, 0, 0, 512, 256, [](u32 x, u32 y) { return (x * 3 & 255) | (y * 5 & 255) << 8 | ((x ^ y) & 255) << 16 | 0x80000000; });
        b.tex0(0x2C00, 8, 0, 9, 8, 1);
        b.reg(0x14, 0);
        b.frame(140, 10, 0, 640, 448);
        sprite(b, 16, 0, 0, 512, 256, 5, 0x80808080);
        b.reg(0x00, 6 | 16 | 256);  // and by UV
        b.reg(0x03, 0);
        b.vertex(100, 200, 5, 0x80808080, 0, 0, 1, 0);
        b.reg(0x03, 256 * 16 | u64{128 * 16} << 16);
        b.vertex(356, 328, 5, 0x80808080, 0, 0, 1, 0);
        check("a picture at its own size", compare(b, 140, 10, 0, 640, 448, true), 0.6, 0.0);
        const u32 before = static_cast<u32>(b.gpu->copies);
        // Uploads over what was drawn, and drawing over them.
        b.upload(140 * 32, 10, 0, 64, 40, 200, 100, [](u32 x, u32 y) { return smooth(x, y, 3, 200, 100); });
        sprite(b, 64, 100, 60, 180, 90, 5, 0x40FF8020);
        check("an upload over a drawing", compare(b, 140, 10, 0, 640, 448, true), 0.6, 0.0);
        if (before != b.gpu->copies) std::printf("FAIL: copies nobody read\n"), ++failures;
    }
    if (mine()) {
        // Render to texture: a small target drawn on, then read back into the frame; the frame read into a half-size
        // 16-bit one, and that one over the frame; masks; then uploads take the small target's place.
        Both b;
        Rng r{std::mt19937_64(21)};
        start(b);
        objects(b, r, 30, true, false);
        b.frame(488, 2, 0, 128, 128);
        b.reg(0x4E, 280 | u64{0xA} << 24 | u64{1} << 32);
        b.reg(0x47, 1u << 16 | 1u << 17);
        sprite(b, 0, 0, 0, 128, 128, 0, 0x30105080);
        objects(b, r, 6, true, false, 128, 128, false);  // no depth, laid out for the frame's width; no alpha past 1, which a target does not keep
        check("a small target", compare(b, 488, 2, 0, 128, 128, true), 2.0, 1.5);
        b.frame(0, 10, 0, 640, 448);
        b.tex0(488 * 32, 2, 0, 7, 7);
        b.reg(0x14, 0x60);
        b.reg(0x08, 5);
        sprite(b, 16 | 64, 50, 50, 306, 306, 9, 0x80808080);
        check("... drawn as a texture", compare(b, 0, 10, 0, 640, 448, false), 2.0, 1.2);

        b.frame(456, 8, 0xA, 512, 256);  // over where the last textures were
        b.tex0(0, 10, 0, 10, 9, 1);
        sprite(b, 16, 0, 0, 512, 256, 0, 0x80808080, 0, 0, 640 / 1024.0f, 448 / 512.0f);
        check("the frame into a 16-bit target", compare(b, 456, 8, 0xA, 512, 256, false), 4.5, 1.2);
        b.frame(0, 10, 0, 640, 448, 0xFF0000FF);
        b.tex0(456 * 32, 8, 0xA, 9, 8);
        b.reg(0x42, 0x68 | u64{0x40} << 32);
        sprite(b, 16 | 64, 0, 0, 640, 448, 0, 0x80808080);
        check("... and back, red masked", compare(b, 0, 10, 0, 640, 448, false), 4.5, 1.5);

        b.upload(488 * 32, 2, 0x13, 0, 0, 128, 64, [](u32 x, u32 y) { return x + y; });
        b.frame(0, 10, 0, 640, 448);
        b.tex0(488 * 32, 2, 0x13, 7, 6, 1);
        b.reg(0x42, 0x44);
        sprite(b, 16, 300, 20, 556, 148, 0, 0x80808080);
        check("a texture where a target was", compare(b, 0, 10, 0, 640, 448, false), 4.5, 1.5);
    }
    if (mine()) {
        // The same place in memory with new texels and new palettes between draws, as the game streams them.
        Both b;
        Rng r{std::mt19937_64(31)};
        start(b);
        for (u32 i = 0; i < 40; ++i) {
            if (r.chance(60)) b.upload(0x3000, 2, 0x13, 0, 0, 128, 64, [i](u32 x, u32 y) { return static_cast<u32>(127 + 120 * std::sin((x + y) * 0.04 + i % 5)); });
            if (r.chance(60)) b.upload(0x3F80, 1, 0, 0, 0, 16, 16, [i](u32 x, u32 y) { return smooth(x + y * 16, y, i % 6, 256, 16); });
            b.tex0(0x3000, 2, 0x13, 7, 6, 0, 1, 0x3F80);
            const float x = static_cast<float>(i % 8 * 80), y = static_cast<float>(i / 8 * 80);
            sprite(b, 16, x, y, x + 80, y + 80, 5, 0x80808080);
        }
        check("streamed texels and palettes", compare(b, 0, 10, 0, 640, 448, false), 1.0, 0.0);
        b.tex0(11264, 2, 0, 7, 6, 1);
        sprite(b, 16, 0, 0, 640, 448, 5, 0x80808080);
        DisplayRegs d{};
        d.pmode = 3 | 0x20 | 0x8000;
        d.display[0] = d.display[1] = 636 | u64{50} << 12 | u64{3} << 23 | u64{2559} << 32 | u64{447} << 44;
        d.dispfb[0] = d.dispfb[1] = u64{10} << 9;
        b.r->present(d, false);
        // The middle of the screen shows the middle of the frame, the sides nothing.
        u64 off = 0;
        for (u32 y = 0; y < 720; ++y)
            for (u32 x = 0; x < 960; ++x) {
                const u32 want = b.soft->mem().read(0, 0, 10, x * 2 / 3, y * 448 / 720), got = b.gpu->shown[y * 1280 + 160 + x];
                for (u32 c = 0; c < 3; ++c) off += static_cast<u32>(std::abs(static_cast<s32>(want >> 8 * c & 255) - static_cast<s32>(got >> 8 * c & 255)));
            }
        const double mean = static_cast<double>(off) / (960 * 720 * 3);
        const bool ok = mean < 3 && b.gpu->shown[700 * 1280 + 100] == 0xFF000000 && b.gpu->shown[20 * 1280 + 1200] == 0xFF000000;
        std::printf("%s the screen: mean %.3f\n", ok ? "ok  " : "FAIL", mean);
        failures += !ok;
        // A picture only uploaded.
        b.upload(300 * 32, 10, 0, 0, 0, 640, 448, [](u32 x, u32 y) { return smooth(x, y, 1, 640, 448); });
        d.dispfb[0] = d.dispfb[1] = 300 | u64{10} << 9;
        b.r->present(d, true);
        const u32 want = smooth(320, 224, 1, 640, 448), got = b.gpu->shown[360 * 1280 + 640];
        for (u32 c = 0; c < 3; ++c)
            if (std::abs(static_cast<s32>(want >> 8 * c & 255) - static_cast<s32>(got >> 8 * c & 255)) > 4) std::printf("FAIL: an uploaded picture: %08X for %08X\n", unsigned(got), unsigned(want)), ++failures, c = 3;
        std::printf("     %s\n%s", b.r->report().c_str(), b.said.c_str());
    }
    if (mine()) {
        // Meshes that never were packets, against the same triangles through the GS's registers.
        for (const bool fogged : {false, true}) {
            Both b;
            Rng r{std::mt19937_64(41 + fogged)};
            start(b);
            some_texture(b, r, true);
            b.reg(0x3D, 0x405060);
            for (u32 k = 0; k < 40; ++k) {
                p3fes360::Mesh m;
                m.prim = 3 | (r.chance(80) ? 8u : 0u) | 16 | (fogged ? 32u : 0u);
                m.fogged = fogged;
                m.vertices = 3 + r.below(200);
                const float cx = 640 * r.unit(), cy = 448 * r.unit(), size = 20 + 200 * r.unit();
                for (u32 i = 0; i < m.vertices; ++i) {
                    p3fes360::MeshVertex& v = m.v[i];
                    v.place[0] = 1600 * 16 + static_cast<s32>((cx + size * (r.unit() - 0.5f)) * 16);
                    v.place[1] = 1600 * 16 + static_cast<s32>((cy + size * (r.unit() - 0.5f)) * 16);
                    v.place[2] = static_cast<s32>(r.below(fogged ? 0xFFFFFF : 0x7FFFFFFF));
                    v.place[3] = static_cast<s32>(r.below(256));
                    v.color = static_cast<u32>(r.g()) | 0x80000000u;
                    v.q = 0.5f + r.unit();
                    v.s = r.unit() * v.q, v.t = r.unit() * v.q;
                }
                for (u32 i = 0; i < m.vertices; ++i)
                    for (int l = 0; l < 3; ++l) m.corners.push_back(static_cast<u16>(r.below(m.vertices)));
                m.corners.resize(std::min<std::size_t>(m.corners.size(), 60) / 3 * 3);
                b.r->draw(m);
                b.soft->write_reg(0, m.prim);
                for (const u16 c : m.corners) {
                    const p3fes360::MeshVertex& v = m.v[c];
                    b.soft->write_reg(0x01, v.color | u64{bits_of(v.q)} << 32);
                    b.soft->write_reg(0x02, bits_of(v.s) | u64{bits_of(v.t)} << 32);
                    const u32 z = static_cast<u32>(v.place[2]);
                    if (fogged) b.soft->write_reg(0x04, static_cast<u32>(v.place[0]) | u64{static_cast<u32>(v.place[1])} << 16 | u64{z} << 32 | u64{static_cast<u32>(v.place[3])} << 56);
                    else b.soft->write_reg(0x05, static_cast<u32>(v.place[0]) | u64{static_cast<u32>(v.place[1])} << 16 | u64{z} << 32);
                }
            }
            check(fogged ? "meshes in fog" : "meshes", compare(b, 0, 10, 0, 640, 448, false), 1.5, 0.5);
        }
    }
    for (const u32 seed : {71u, 72u}) {
        if (!mine()) continue;
        // A crowded room as the game sends it: blending and the alpha test on for everything, the materials by turns, most
        // of them opaque after all; then small pictures side by side. What waits together must come out as it does one
        // object at a time, to the bit, in far fewer draws and with nearly no pixel asked for its alpha.
        Both all, one;
        u64 before[2] = {};
        for (Both* b : {&all, &one}) {
            Rng r{std::mt19937_64(seed)};
            start(*b);
            for (u32 n = 0; n < 6; ++n)
                b->upload(13400 + n * 128, 1, 0, 0, 0, 64, 64, [n](u32 x, u32 y) {
                    const u32 a = n < 4 ? 0x80 : n == 4 ? (x / 8 + y / 8) % 2 * 0x80 : 0x20 + x;
                    return (smooth(x, y, n, 64, 64) & 0xFFFFFF) | a << 24;
                });
            b->reg(0x08, 0);
            b->reg(0x42, 0x44);
            b->r->flush();
            before[b == &one] = b->gpu->draws;
            b->reg(0x47, 1 | 5 << 1 | 0x40 << 4 | 1 << 12 | 1u << 16 | 2u << 17);
            float x = 0, y = 0, step = 0;
            u32 z = 0;
            for (u32 o = 0; o < 140; ++o) {
                const u32 n = r.chance(4) ? 4 + r.below(2) : r.below(4), a = r.chance(3) ? 0x50 : 0x80;
                b->tex0(13400 + n * 128, 1, 0, 6, 6);
                b->reg(0x00, 4 | 8 | 16 | 32 | 64);
                if (o % 7 != 3) x = r.unit() * 600, y = r.unit() * 400, step = 8 + r.unit() * 40, z = 1000 + o * 7919 % 140 * 400;  // else another on the same place
                for (u32 i = 0; i < 12; ++i)
                    b->vertex(x + step * (i / 2), y + step * (i % 2) + i, z + i * 20, (90 + i * 6) | (150 - i * 5) << 8 | 120 << 16 | a << 24, 0.2f * i, 0.9f * (i % 2), 1 + 0.01f * i, 200 - i * 4);
                if (b == &one) b->r->flush();
            }
            b->reg(0x4E, 280 | u64{0xA} << 24 | u64{1} << 32);
            b->reg(0x47, 1u << 16 | 1u << 17);
            for (u32 o = 0; o < 60; ++o) {
                const u32 n = r.below(6);
                b->tex0(13400 + n * 128, 1, 0, 6, 6);
                const float x = o % 10 * 62.0f + r.below(12), y = 40.0f + o / 10 * 60.0f;
                sprite(*b, 16 | 64, x, y, x + 56, y + 50, 0, 0x60808080);
                if (b == &one) b->r->flush();
            }
        }
        check("a crowded room", compare(all, 0, 10, 0, 640, 448, false), 1.5, 1.0);
        const Surface s = all.r->surface(0), s1 = one.r->surface(0);
        u32 apart = 0;
        for (u32 y = 0; y < s.h; ++y)
            for (u32 x = 0; x < s.w; ++x) apart += all.gpu->pixel(s, x, y) != one.gpu->pixel(s1, x, y);
        const u64 draws = all.gpu->draws - before[0], single = one.gpu->draws - before[1], share = all.gpu->asked * 100 / all.gpu->pixels;
        const bool ok = !apart && draws * 2 < single && share < 10;
        std::printf("%s %u pixels apart from one by one; %u draws for %u, %u%% of the pixels asked for their alpha\n", ok ? "ok  " : "FAIL", unsigned(apart), unsigned(draws), unsigned(single), unsigned(share));
        failures += !ok;
    }
    if (mine()) {
        // The game's shadows: a figure black on a small target, whose lower part three gradients then soften, only
        // where the figure is.
        Both b;
        start(b);
        b.frame(488, 2, 0, 128, 128);
        b.reg(0x4E, 280 | u64{0xA} << 24 | u64{1} << 32);
        b.reg(0x47, 1u << 16 | 1u << 17);
        sprite(b, 0, 0, 0, 128, 128, 0, 0x00000000);
        sprite(b, 0, 40, 10, 90, 118, 0, 0x80000000);
        for (const u32 datm : {1u, 0u}) {
            b.reg(0x47, 1u << 12 | 1u << 1 | datm << 15 | 1u << 14 | 1u << 16 | 1u << 17);
            b.reg(0x42, 0x44);
            b.reg(0x00, 4 | 8 | 64);
            const float y0 = datm ? 48 : 10, y1 = datm ? 128 : 40;
            b.vertex(0, y0, 0, 0x00FFFFFF, 0, 0, 1, 0, false);
            b.vertex(128, y0, 0, 0x00FFFFFF, 0, 0, 1, 0, false);
            b.vertex(0, y1, 0, 0x60FF80FF, 0, 0, 1, 0);
            b.vertex(128, y1, 0, 0x60FF80FF, 0, 0, 1, 0);
            check(datm ? "drawn where alpha is set" : "... where it is not", compare(b, 488, 2, 0, 128, 128, true), 0.8, 0.1);
        }
        const u32 outside = b.gpu->pixel(b.r->surface(488), 5, 100);
        if (outside & 0xFFFFFF) std::printf("FAIL: %08X beside the figure\n", unsigned(outside)), ++failures;
    }
    if (mine()) {
        // The same over the frame, with textures and tests, and more of them than get a new look at it.
        Both b;
        Rng r{std::mt19937_64(51)};
        start(b);
        objects(b, r, 60, false, false);
        for (u32 i = 0; i < 14; ++i) {
            some_texture(b, r, false);
            const u32 test = i % 3 == 2 ? 1 | 5 << 1 | 0x40 << 4 : 0;
            b.reg(0x47, test | 1u << 14 | (i & 1) << 15 | 1u << 16 | 1u << 17);
            const float x = static_cast<float>(i % 5 * 128), y = static_cast<float>(i / 5 * 150);
            sprite(b, (i % 4 ? 16 : 0) | (i % 3 ? 64 : 0), x, y, x + 120, y + 140, 5, 0x80C0A060);
        }
        check("by the frame's alpha", compare(b, 0, 10, 0, 640, 448, false), 1.2, 1.2);
    }
    if (mine()) {
        // More pictures than there is room for: each comes back as it was left, and the frame's depth stays.
        Both b;
        Rng r{std::mt19937_64(61)};
        start(b);
        objects(b, r, 40, false, false);
        b.reg(0x4E, 280 | u64{0xA} << 24 | u64{1} << 32);
        for (const u32 at : {140u, 424u}) {
            const bool small = at != 140;
            b.frame(at, small ? 8 : 10, small ? 0xA : 0, small ? 512 : 640, small ? 256 : 448);
            b.tex0(11264, 2, 0, 7, 6, 1);
            sprite(b, 16, 0, 0, 640, 448, 0, 0x80808080);
            objects(b, r, 10, true, false, 512, 256, false);
        }
        b.reg(0x4E, 280 | u64{0xA} << 24);
        b.frame(0, 10, 0, 640, 448);
        objects(b, r, 20, false, false);
        check("the frame, back again", compare(b, 0, 10, 0, 640, 448, false), 1.2, 0.6);
        check("... and another", compare(b, 140, 10, 0, 640, 448, false), 2.2, 1.6);
        check("... and the last", compare(b, 424, 8, 0xA, 512, 256, false), 4.5, 1.6);
        const std::string said = b.r->report();
        if (said.find(" 0 lost") == std::string::npos || (said.find(" 0 drawn back") != std::string::npos) != (g_scale == 1)) std::printf("FAIL: %s\n", said.c_str()), ++failures;
    }
    if (mine()) {
        // The game clears its pictures with the scissor open to all of the GS's space: they are as high as ever, the
        // frame as fine as asked. A palette in the last blocks before a shadow takes nothing from the shadow.
        Both b;
        start(b);
        const auto cleared = [&](u32 fbp, u32 bw, u32 w, u32 h, u32 colour) {
            b.frame(fbp, bw, 0, 1024, 1024);
            b.reg(0x47, 1u << 16 | 1u << 17);
            sprite(b, 0, 0, 0, static_cast<float>(w), static_cast<float>(h), 0, colour);
            b.frame(fbp, bw, 0, w, h);
        };
        cleared(140, 10, 640, 448, 0x80604020);
        const auto palette = [](u32 x, u32 y) { return smooth(x + y * 16, y, 3, 256, 16); };
        b.reg(0x4E, 280 | u64{0xA} << 24 | u64{1} << 32);
        cleared(504, 2, 128, 128, 0x00000000);
        sprite(b, 0, 40, 10, 90, 118, 0, 0x80203040);
        sprite(b, 0, 10, 60, 120, 90, 0, 0x80A05070);
        b.upload(503 * 32 + 28, 1, 0, 0, 0, 16, 16, palette);
        b.upload(503 * 32 + 26, 1, 2, 0, 0, 16, 16, palette);
        b.upload(502 * 32 + 16, 2, 0x14, 0, 0, 128, 64, [](u32 x, u32 y) { return (x / 9 + y / 11) % 16; });
        b.upload(503 * 32 + 16, 2, 0x13, 0, 0, 64, 32, [](u32 x, u32 y) { return x + y; });
        b.reg(0x4E, 280 | u64{0xA} << 24);
        b.frame(140, 10, 0, 640, 448);
        b.tex0(504 * 32, 2, 0, 7, 7, 1);
        sprite(b, 16, 20, 40, 620, 400, 5, 0x80808080);
        check("a shadow with palettes beside it", compare(b, 140, 10, 0, 640, 448, false), 1.0, 0.3);
        const std::string said = b.r->report();
        const Surface frame = b.r->surface(140), shadow = b.r->surface(504);
        if (said.find(" 0 lost") == std::string::npos || frame.scale != g_scale || frame.h != 448 * g_scale || shadow.h != 128)
            std::printf("FAIL: frame %u rows at %u, shadow %u rows; %s\n", unsigned(frame.h), unsigned(frame.scale), unsigned(shadow.h), said.c_str()), ++failures;
    }
}

int main(int argc, char** argv) {
    if (argc > 1) g_scale = static_cast<u32>(std::atoi(argv[1]));
    if (argc > 3) g_part = static_cast<u32>(std::atoi(argv[2])), g_parts = static_cast<u32>(std::atoi(argv[3]));
    scenes();
    std::printf(failures ? "%d FAILED\n" : "all close\n", failures);
    return failures ? 1 : 0;
}

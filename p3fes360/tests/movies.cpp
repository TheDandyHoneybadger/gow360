// compat/movies.cpp against the decomp's own versions of the same functions.
#include <doctest.h>

#include "mpeg_video.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <random>

using namespace p3fes;
using namespace p3fes::ipu::mpeg2;

TEST_CASE("the colour conversion gives the same bytes") {
    std::mt19937 g(1);
    alignas(16) u8 raw[384], a[1024], b[1024 + 16];
    for (int round = 0; round < 400; ++round) {
        for (u8& v : raw) v = static_cast<u8>(round < 200 ? g() : (g() & 1 ? 255 : g() & 15));
        CscParams p;
        if (round % 10 == 9) p.th0 = 20, p.th1 = 90;
        if (round % 10 == 8) p.rgb16 = p.dither = true;
        const std::size_t n = p.rgb16 ? 512 : 1024;
        u8* out = b + (round & 1 ? 16 : 4);
        csc_reference(raw, p, a);
        csc(raw, p, out);
        CHECK(std::memcmp(a, out, n) == 0);
    }
}

TEST_CASE("the IDCT is the defining sum's, but for a sample's neighbour now and then") {
    std::mt19937 g(2);
    alignas(16) s16 a[64], b[64];
    int samples = 0, off = 0;
    for (int round = 0; round < 20000; ++round) {
        s32 f[64] = {};
        const int kind = round % 4, n = kind == 0 ? 1 : kind == 1 ? 3 : kind == 2 ? 12 : 64;
        for (int k = 0; k < n; ++k) f[g() % (kind == 1 ? 10 : 64)] = static_cast<s32>(g() % 1201) - 600;
        if (kind == 3 && round % 8 == 7)
            for (s32& v : f) v = static_cast<s32>(g() % 4096) - 2048;
        f[0] = static_cast<s32>(g() % 4096) - 2048;
        idct(f, a);
        idct_fast(f, b);
        for (int i = 0; i < 64; ++i, ++samples) {
            REQUIRE(std::abs(a[i] - b[i]) <= 1);
            off += a[i] != b[i];
        }
    }
    MESSAGE(off, " of ", samples, " samples differ");
    CHECK(off * 200 < samples);
    // Sums of these four coefficients are eighths, so halves are common: every one is rounded alike.
    for (int round = 0; round < 5000; ++round) {
        s32 f[64] = {};
        for (int c : {0, 4, 32, 36}) f[c] = static_cast<s32>(g() % 1001) - 500;
        idct(f, a);
        idct_fast(f, b);
        CHECK(std::memcmp(a, b, sizeof a) == 0);
    }
}

namespace p3fes::native::movies {
struct MovieTest {
    static void run() {
        std::mt19937 g(3);
        MpegDecoder d;
        d.mbw_ = 4, d.mbh_ = 3;
        MpegDecoder::Frame ref, a, b;
        for (auto* f : {&ref, &a, &b}) d.alloc(*f);
        for (auto* p : {&ref.y, &ref.cb, &ref.cr})
            for (u8& v : *p) v = static_cast<u8>(g());
        alignas(16) u8 y[2][256], cb[2][64], cr[2][64];
        for (int i = 0; i < 256; ++i) y[0][i] = y[1][i] = static_cast<u8>(g());
        for (int i = 0; i < 64; ++i) cb[0][i] = cb[1][i] = cr[0][i] = cr[1][i] = static_cast<u8>(g());
        alignas(16) s16 residual[384];
        for (int round = 0; round < 20000; ++round) {
            const unsigned mbx = g() % 4, mby = g() % 3;
            const int span = round & 1 ? 40 : 300, mx = static_cast<int>(g() % (2 * span)) - span, my = static_cast<int>(g() % (2 * span)) - span;
            const bool average = g() & 1;
            d.predict_reference(ref, mx, my, mbx, mby, average, y[0], cb[0], cr[0]);
            d.predict(ref, mx, my, mbx, mby, average, y[1], cb[1], cr[1]);
            REQUIRE(std::memcmp(y[0], y[1], 256) == 0);
            REQUIRE(std::memcmp(cb[0], cb[1], 64) == 0);
            REQUIRE(std::memcmp(cr[0], cr[1], 64) == 0);
            for (s16& v : residual) v = static_cast<s16>(static_cast<int>(g() % 512) - 256);
            const bool intra = g() % 3 == 0;
            const s16* r = intra || g() % 3 ? residual : nullptr;
            d.store_mb_reference(a, mbx, mby, y[0], cb[0], cr[0], r, 0, intra);
            d.store_mb(b, mbx, mby, y[0], cb[0], cr[0], r, 0, intra);
            REQUIRE(a.y == b.y);
            REQUIRE(a.cb == b.cb);
            REQUIRE(a.cr == b.cr);
        }
    }
};
}

TEST_CASE("motion compensation and the sum with the residual give the same bytes") { p3fes::native::movies::MovieTest::run(); }

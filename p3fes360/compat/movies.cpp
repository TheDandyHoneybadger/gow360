// The costly parts of a movie's picture for the Xenon, in place of the decomp's: the IDCT, the colour conversion, motion
// compensation and the sum with the residual. The last three give the decomp's very bytes. Its IDCT is the defining sum in
// doubles; this one is two passes in floats, which rounds the odd sample to its neighbour (tests/movies.cpp).
#include "mpeg_video.h"
#include "pool.h"
#include "vec.h"

#include <algorithm>
#include <cmath>

using namespace p3fes360::vec;

namespace p3fes::ipu::mpeg2 {

namespace {

// v << n, hidden from the compiler: it would turn a sum of shifts back into VMX's multiply, which Xenia skips.
P3_VEC I8 shl(I8 v, int n) {
    v <<= n;
#if defined(__ALTIVEC__)
    __asm__("" : "+v"(v));
#endif
    return v;
}

struct Basis {
    alignas(16) float across[8][8];  // [u][x]
    float down[8][4];                // [v][y], y < 4; row 7 - y has the odd v negated
    Basis() {
        const double pi = std::acos(-1.0);
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x) {
                const double c = (u == 0 ? std::sqrt(0.125) : 0.5) * std::cos((2 * x + 1) * u * pi / 16);
                across[u][x] = static_cast<float>(c);
                if (x < 4) down[u][x] = static_cast<float>(c);
            }
    }
};
const Basis kBasis;

} // namespace

void idct_fast(const s32 in[64], s16 out[64]) {
    s32 any = 0;
    for (int i = 1; i < 64; ++i) any |= in[i];
    if (!any) {  // round half up, as below
        const int dc = std::clamp((in[0] + 4) >> 3, -256, 255);
        for (int i = 0; i < 64; ++i) out[i] = static_cast<s16>(dc);
        return;
    }
    alignas(16) float f[64];
    for (int i = 0; i < 64; i += 4) {
        const F4 r = __builtin_convertvector((I4)load16(reinterpret_cast<const u8*>(in + i)), F4);
        std::memcpy(f + i, &r, 16);
    }
    F4 even[4][2] = {}, odd[4][2] = {};
    for (int v = 0; v < 8; ++v) {
        F4 l = {}, r = {};
        bool used = false;
        for (int u = 0; u < 8; ++u) {
            if (!in[v * 8 + u]) continue;
            used = true;
            const F4 s = splat(f[v * 8 + u]);
            l += s * *reinterpret_cast<const F4*>(kBasis.across[u]);
            r += s * *reinterpret_cast<const F4*>(kBasis.across[u] + 4);
        }
        if (!used) continue;
        F4(&half)[4][2] = v & 1 ? odd : even;
        for (int y = 0; y < 4; ++y) {
            const F4 c = splat(kBasis.down[v][y]);
            half[y][0] += c * l;
            half[y][1] += c * r;
        }
    }
    // Sums that end in exactly .5 go up in the decomp's; here such a sum may come out a little less, hence the 1/4096.
    const F4 bias = splat(256.5f + 1.0f / 4096), top = splat(511.5f), zero = {};
    const auto whole = [&](F4 s) {
        s += bias;
        s = s < zero ? zero : s;
        s = s > top ? top : s;
        return __builtin_convertvector(s, I4) - 256;
    };
    for (int y = 0; y < 4; ++y) {
        const I8 a = narrow(whole(even[y][0] + odd[y][0]), whole(even[y][1] + odd[y][1]));
        const I8 b = narrow(whole(even[y][0] - odd[y][0]), whole(even[y][1] - odd[y][1]));
        store16(reinterpret_cast<u8*>(out + y * 8), (U16)a);
        store16(reinterpret_cast<u8*>(out + (7 - y) * 8), (U16)b);
    }
}

// (149 max(0, Y - 16) + chroma + 64) >> 7 needs 17 bits. Less 16384 and saturated it keeps every value that is not
// clamped to 0 or 255 anyway.
void csc(const u8 raw8[384], const CscParams& p, u8* out) {
    if (p.rgb16 || p.th0 || p.th1) {
        csc_reference(raw8, p, out);
        return;
    }
    const U16 alpha = U16{} + 0x80;
    const auto split = [](I8 v, I8& lo, I8& hi) {  // each sample twice
        lo = __builtin_shufflevector(v, v, 0, 0, 1, 1, 2, 2, 3, 3);
        hi = __builtin_shufflevector(v, v, 4, 4, 5, 5, 6, 6, 7, 7);
    };
    const auto finish = [](I8 lo, I8 hi) { return pack_sat((lo >> 7) + 128, (hi >> 7) + 128); };
    for (unsigned c = 0; c < 8; ++c) {
        const I8 cb = low_half(load8(raw8 + 256 + c * 8)) - 128, cr = low_half(load8(raw8 + 320 + c * 8)) - 128;
        I8 r[2], g[2], b1[2], b2[2];
        split(shl(cr, 7) + shl(cr, 6) + shl(cr, 3) + shl(cr, 2) + 64, r[0], r[1]);
        split(64 - shl(cb, 5) - shl(cb, 4) - shl(cb, 1) - shl(cr, 6) - shl(cr, 5) - shl(cr, 3), g[0], g[1]);
        split(cb << 8, b1[0], b1[1]);
        split((cb << 1) + 64, b2[0], b2[1]);
        for (unsigned y = c * 2; y < c * 2 + 2; ++y) {
            const U16 luma = load16(raw8 + y * 16);
            I8 l[2] = {low_half(luma) - 16, high_half(luma) - 16};
            for (I8& v : l) {
                v &= ~(v < 0);
                v = (I8)((U8)shl(v, 7) + (U8)shl(v, 4) + (U8)shl(v, 2) + (U8)v - 16384);
            }
            const U16 red = finish(add_sat(l[0], r[0]), add_sat(l[1], r[1]));
            const U16 green = finish(add_sat(l[0], g[0]), add_sat(l[1], g[1]));
            const U16 blue = finish(add_sat(add_sat(l[0], b1[0]), b2[0]), add_sat(add_sat(l[1], b1[1]), b2[1]));
            const U16 rg0 = __builtin_shufflevector(red, green, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
            const U16 rg1 = __builtin_shufflevector(red, green, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
            const U16 ba0 = __builtin_shufflevector(blue, alpha, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
            const U16 ba1 = __builtin_shufflevector(blue, alpha, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
            u8* row = out + y * 64;
            store16(row, (U16)__builtin_shufflevector((U8)rg0, (U8)ba0, 0, 8, 1, 9, 2, 10, 3, 11));
            store16(row + 16, (U16)__builtin_shufflevector((U8)rg0, (U8)ba0, 4, 12, 5, 13, 6, 14, 7, 15));
            store16(row + 32, (U16)__builtin_shufflevector((U8)rg1, (U8)ba1, 0, 8, 1, 9, 2, 10, 3, 11));
            store16(row + 48, (U16)__builtin_shufflevector((U8)rg1, (U8)ba1, 4, 12, 5, 13, 6, 14, 7, 15));
        }
    }
}

} // namespace p3fes::ipu::mpeg2

namespace p3fes::native::movies {

namespace {

// An N x N block of a w x h plane at (x0, y0), half a sample on in x and y as hx and hy say; past the plane's edges its
// edge samples. `average` halves it with what `dst` holds. `low_rounding`: libmpeg's quirk (mpeg_video.cpp, _rix_111).
template <int N>
void predict_plane(const std::vector<u8>& plane, int w, int h, int x0, int y0, bool hx, bool hy, bool averaged, bool low_rounding, u8* dst) {
    const u8* src = plane.data();
    std::ptrdiff_t step = w;
    u8 edge[(N + 1) * (N + 1)];
    if (x0 < 0 || y0 < 0 || x0 + N + hx > w || y0 + N + hy > h) {
        for (int y = 0; y < N + hy; ++y)
            for (int x = 0; x < N + hx; ++x)
                edge[y * (N + 1) + x] = src[std::clamp(y0 + y, 0, h - 1) * step + std::clamp(x0 + x, 0, w - 1)];
        src = edge;
        step = N + 1;
    } else {
        src += y0 * step + x0;
    }
    const auto load = [](const u8* p) { return N == 16 ? load16(p) : load8(p); };
    for (int y = 0; y < N; ++y, src += step, dst += N) {
        U16 v = load(src);
        if (hx && hy) {
            const U16 b = load(src + 1), c = load(src + step), d = load(src + step + 1);
            const short round = low_rounding && y > 0 ? 1 : 2;
            const I8 lo = (low_half(v) + low_half(b) + low_half(c) + low_half(d) + round) >> 2;
            const I8 hi = N == 16 ? (high_half(v) + high_half(b) + high_half(c) + high_half(d) + round) >> 2 : lo;
            v = pack_sat(lo, hi);
        } else if (hx) {
            v = average(v, load(src + 1));
        } else if (hy) {
            v = average(v, load(src + step));
        }
        if (averaged) v = average(v, load(dst));
        if constexpr (N == 16) store16(dst, v);
        else store8(dst, v);
    }
}

// Prediction (none: 0) plus residual (none: 0), clamped to a byte.
template <int N>
void sum_plane(std::vector<u8>& plane, std::size_t step, std::size_t at, const u8* pred, const s16* residual) {
    u8* out = plane.data() + at;
    for (int y = 0; y < N; ++y, out += step) {
        U16 v = {};
        if (pred) v = N == 16 ? load16(pred + y * N) : load8(pred + y * N);
        if (residual) {
            const u8* r = reinterpret_cast<const u8*>(residual + y * N);
            const I8 a = add_sat(low_half(v), (I8)load16(r));
            v = pack_sat(a, N == 16 ? add_sat(high_half(v), (I8)load16(r + 16)) : a);
        }
        if constexpr (N == 16) store16(out, v);
        else store8(out, v);
    }
}

} // namespace

void MpegDecoder::predict(const Frame& ref, int mx, int my, unsigned mbx, unsigned mby, bool average, u8* py, u8* pcb, u8* pcr) const {
    const int w = static_cast<int>(mbw_ * 16u), h = static_cast<int>(mbh_ * 16u);
    const int x = static_cast<int>(mbx), y = static_cast<int>(mby), cx = mx / 2, cy = my / 2;
    predict_plane<16>(ref.y, w, h, x * 16 + (mx >> 1), y * 16 + (my >> 1), mx & 1, my & 1, average, average, py);
    predict_plane<8>(ref.cb, w / 2, h / 2, x * 8 + (cx >> 1), y * 8 + (cy >> 1), cx & 1, cy & 1, average, false, pcb);
    predict_plane<8>(ref.cr, w / 2, h / 2, x * 8 + (cx >> 1), y * 8 + (cy >> 1), cx & 1, cy & 1, average, false, pcr);
}

void MpegDecoder::store_mb(Frame& dst, unsigned mbx, unsigned mby, const u8* py, const u8* pcb, const u8* pcr, const s16* raw16,
                           unsigned, bool intra) const {
    if (intra) py = pcb = pcr = nullptr;
    const std::size_t w = std::size_t{mbw_} * 16, at = std::size_t{mby} * 8 * (w / 2) + mbx * 8;
    sum_plane<16>(dst.y, w, std::size_t{mby} * 16 * w + mbx * 16, py, raw16);
    sum_plane<8>(dst.cb, w / 2, at, pcb, raw16 ? raw16 + 256 : nullptr);
    sum_plane<8>(dst.cr, w / 2, at, pcr, raw16 ? raw16 + 320 : nullptr);
}

namespace {
p3fes360::Pool g_helpers;
}
void movie_helpers(unsigned count, const unsigned* hardware) { g_helpers.start(count, hardware); }
unsigned movie_helpers() { return g_helpers.size(); }

// A picture's slices, several at a time. `e` stands at the first one's start code and ends at the first start code that
// is no slice's, as when they are decoded in turn. They need nothing of one another, unless one runs on into the next
// one's macroblocks: then the order counts, and as after any error the caller does the whole picture again in turn
// (false, with `e` where it was).
bool MpegDecoder::slices(DirectEngine& e, Frame& dst) {
    struct Work {
        DirectEngine from;
        unsigned row;
        int last;
    };
    std::vector<Work> work;
    DirectEngine at = e;
    for (;;) {
        if (!at.next_code()) return false;
        const unsigned code = at.peek(32) & 0xFFu;
        if (code < 0x01 || code > 0xAF) break;
        at.skip(32);
        work.push_back({at, code - 1u, 0});
    }
    std::atomic<unsigned> next{0};
    std::atomic<bool> failed{false};
    std::vector<SliceState> done(g_helpers.size() + 1);
    g_helpers.share([&](unsigned who) {
        SliceState s = slice_;
        s.st = {};
        for (unsigned i; !failed.load(std::memory_order_relaxed) && (i = next.fetch_add(1, std::memory_order_relaxed)) < work.size();) {
            if (slice(work[i].from, dst, work[i].row, s) != Status::Shown) failed = true;
            work[i].last = s.last;
        }
        done[who] = s;
    });
    if (failed) return false;
    for (std::size_t i = 1; i < work.size(); ++i)
        if (work[i - 1].last >= static_cast<int>(work[i].row * mbw_)) return false;
    for (const SliceState& s : done) st_.add(s.st);
    e = at;
    return true;
}

void MpegDecoder::output(Engine& e, const Frame& f, bool rgb32, u8* out) const {
    const std::size_t w = std::size_t{mbw_} * 16, cw = w / 2, each = rgb32 ? 1024 : 384;
    std::atomic<unsigned> next{0};
    const auto columns = [&](unsigned) {
        alignas(16) u8 raw8[384];
        for (unsigned c; (c = next.fetch_add(1, std::memory_order_relaxed)) < mbw_;)
            for (unsigned r = 0; r < mbh_; ++r) {
                for (unsigned y = 0; y < 16; ++y) store16(raw8 + y * 16, load16(f.y.data() + (r * 16 + y) * w + c * 16));
                for (unsigned y = 0; y < 8; ++y) {
                    store8(raw8 + 256 + y * 8, load8(f.cb.data() + (r * 8 + y) * cw + c * 8));
                    store8(raw8 + 320 + y * 8, load8(f.cr.data() + (r * 8 + y) * cw + c * 8));
                }
                u8* to = out + (std::size_t{c} * mbh_ + r) * each;
                if (rgb32) e.csc(raw8, 1, to);
                else std::memcpy(to, raw8, 384);
            }
    };
    if (e.direct()) g_helpers.share(columns);
    else columns(0);
}

} // namespace p3fes::native::movies

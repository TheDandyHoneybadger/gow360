#include "model.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace p3fes360::gpu {
namespace {

float as_float(u32 v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
float saturate(float v) { return v > 0 ? std::min(v, 1.0f) : 0.0f; }

struct Rgba {
    float c[4];
};

Rgba texel(const Image& i, const std::vector<u32>& px, s32 x, s32 y, bool wrap_u, bool wrap_v) {
    const s32 w = static_cast<s32>(i.w), h = static_cast<s32>(i.h);
    x = wrap_u ? ((x % w) + w) % w : std::clamp(x, 0, w - 1);
    y = wrap_v ? ((y % h) + h) % h : std::clamp(y, 0, h - 1);
    const u32 v = px[static_cast<u32>(y) * i.pitch + static_cast<u32>(x)];
    return {{(v >> 24) / 255.0f, (v >> 16 & 255) / 255.0f, (v >> 8 & 255) / 255.0f, (v & 255) / 255.0f}};
}

float factor(Factor f, float sa, float da, float k) {
    switch (f) {
    case Factor::Zero: return 0;
    case Factor::One: return 1;
    case Factor::SrcAlpha: return sa;
    case Factor::InvSrcAlpha: return 1 - sa;
    case Factor::DstAlpha: return da;
    case Factor::InvDstAlpha: return 1 - da;
    case Factor::Const: return k;
    default: return 1 - k;
    }
}

} // namespace

Model::Model() : color_(kTiles * 1280, 0xCDCDCDCD), vertices_(4096 * kVertexWords), depth_(kTiles * 1280, 0.77f) {}

bool Model::new_image(Image& out, u32 w, u32 h) {
    Stored& s = images_[next_];
    s.texels.assign(std::size_t{(w + 63) & ~63u} * h, 0xDEADBEEF);
    s.image = {next_++, w, h, (w + 63) & ~63u, s.texels.data()};
    out = s.image;
    return true;
}

volatile u32* Model::vertices(u32& room) {
    std::fill(vertices_.begin(), vertices_.end(), 0x7FC00000);
    room = static_cast<u32>(vertices_.size()) / kVertexWords;
    return vertices_.data();
}

void Model::draw(const State& s, u32 first, u32 count) {
    ++draws;
    triangles += count / 3;
    const Stored* t = s.image ? &images_.at(s.image) : nullptr;
    const Stored* under = s.under ? &images_.at(s.under) : nullptr;
    for (u32 i = 0; i + 2 < count; i += 3) triangle(s, t, under, vertices_.data() + (first + i) * kVertexWords);
}

void Model::triangle(const State& s, const Stored* t, const Stored* under, const u32* words) {
    // Coverage in sixteenths, a sample on a top or left edge inside, as the GPU and the GS both have it.
    const u32* v[3] = {words, words + kVertexWords, words + 2 * kVertexWords};
    double X[3], Y[3];
    for (int i = 0; i < 3; ++i) X[i] = double{as_float(v[i][0])} * s.to.scale, Y[i] = double{as_float(v[i][1])} * s.to.scale;
    double area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
    if (area == 0) return;
    if (area < 0) {
        std::swap(v[1], v[2]);
        std::swap(X[1], X[2]);
        std::swap(Y[1], Y[2]);
        area = -area;
    }
    const s32 x0 = std::max<s32>(s.x, static_cast<s32>(std::ceil(std::min({X[0], X[1], X[2]}))));
    const s32 y0 = std::max<s32>(s.y, static_cast<s32>(std::ceil(std::min({Y[0], Y[1], Y[2]}))));
    const s32 x1 = std::min<s32>(std::min<s32>(s.x + s.w, s.to.w) - 1, static_cast<s32>(std::floor(std::max({X[0], X[1], X[2]}))));
    const s32 y1 = std::min<s32>(std::min<s32>(s.y + s.h, s.to.h) - 1, static_cast<s32>(std::floor(std::max({Y[0], Y[1], Y[2]}))));
    const Constants& k = s.k;
    for (s32 y = y0; y <= y1; ++y) {
        for (s32 x = x0; x <= x1; ++x) {
            double w[3];
            bool in = true;
            for (int i = 0; i < 3 && in; ++i) {
                const int a = (i + 1) % 3, b = (i + 2) % 3;
                w[i] = (X[b] - X[a]) * (y - Y[a]) - (Y[b] - Y[a]) * (x - X[a]);
                in = w[i] > 0 || (w[i] == 0 && (Y[b] < Y[a] || (Y[b] == Y[a] && X[b] > X[a])));
            }
            if (!in) continue;
            const auto at = [&](auto&& of) {
                return static_cast<float>((w[0] * of(v[0]) + w[1] * of(v[1]) + w[2] * of(v[2])) / area);
            };
            const auto word = [&](int n) { return at([n](const u32* p) { return static_cast<double>(as_float(p[n])); }); };

            // shaders/gs.vert and gs.frag
            Rgba c;
            for (int i = 0; i < 4; ++i) c.c[i] = at([i](const u32* p) { return (p[4] >> (8 * i) & 255) / 255.0; });
            const float va = c.c[3] * 1.9921875f;
            float a = k.alpha_vertex * va;
            if (t) {
                const float q = word(7);
                float uv[2] = {word(5) / q, word(6) / q};
                for (int i = 0; i < 2; ++i) uv[i] = std::min(std::max(uv[i] * k.uv_scale[i] + k.uv_offset[i], k.uv_low[i]), k.uv_high[i]);
                const float u = uv[0] * static_cast<float>(t->image.w), vv = uv[1] * static_cast<float>(t->image.h);
                Rgba e;
                if (!std::isfinite(u) || !std::isfinite(vv) || std::fabs(u) > 1e8f || std::fabs(vv) > 1e8f) {
                    e = {{0, 0, 0, 0}};
                } else if (s.linear) {
                    const float fu = std::floor(u - 0.5f), fv = std::floor(vv - 0.5f), du = u - 0.5f - fu, dv = vv - 0.5f - fv;
                    const s32 iu = static_cast<s32>(fu), iv = static_cast<s32>(fv);
                    const Rgba p = texel(t->image, t->texels, iu, iv, s.wrap_u, s.wrap_v), q1 = texel(t->image, t->texels, iu + 1, iv, s.wrap_u, s.wrap_v);
                    const Rgba r = texel(t->image, t->texels, iu, iv + 1, s.wrap_u, s.wrap_v), q2 = texel(t->image, t->texels, iu + 1, iv + 1, s.wrap_u, s.wrap_v);
                    for (int i = 0; i < 4; ++i) e.c[i] = (p.c[i] * (1 - du) + q1.c[i] * du) * (1 - dv) + (r.c[i] * (1 - du) + q2.c[i] * du) * dv;
                } else {
                    e = texel(t->image, t->texels, static_cast<s32>(std::floor(u)), static_cast<s32>(std::floor(vv)), s.wrap_u, s.wrap_v);
                }
                const float ta = e.c[3] * k.alpha_scale + k.alpha_offset;
                for (int i = 0; i < 3; ++i) c.c[i] = saturate(e.c[i] * (1 + (c.c[i] * 1.9921875f - 1) * k.modulate) + va * (128 / 255.0f) * k.highlight);
                a = std::min(k.alpha_both * ta * va + k.alpha_texel * ta + k.alpha_vertex * va, 1.9921875f);
            }
            if ((a - k.test_low) * (k.test_high - a) * k.test_sign < 0) continue;
            if (under && ((under->texels[static_cast<u32>(y) * under->image.pitch + static_cast<u32>(x)] & 255) / 255.0f - 254.5f / 255) * k.under_sign < 0) continue;
            const float f = word(3);
            for (int i = 0; i < 3; ++i) c.c[i] = saturate((k.fog[i] + (c.c[i] - k.fog[i]) * f) * (a * k.premultiply[0] + k.premultiply[1]));
            const float sa = saturate(a * k.out_alpha[0] + k.out_alpha[1]);

            if (s.depth_test) {
                float& d = depth_[place(s.to.depth, s.to.w, static_cast<u32>(x), static_cast<u32>(y))];
                const float z = std::floor(saturate(word(2)) * 16777215.0f + 0.5f);
                if (s.compare == Compare::GreaterEqual ? z < d : s.compare == Compare::Greater && z <= d) continue;
                if (s.depth_write) d = z;
            }
            u32& to = color_[place(s.to.color, s.to.w, static_cast<u32>(x), static_cast<u32>(y))];
            const float da = (to >> 24) / 255.0f;
            u32 out = 0;
            for (int i = 0; i < 4; ++i) {
                float r = sa;
                if (i < 3) {
                    const float src = c.c[i] * factor(s.src, sa, da, s.constant), dst = (to >> (8 * i) & 255) / 255.0f * factor(s.dst, sa, da, s.constant);
                    r = saturate(s.op == Op::Add ? src + dst : s.op == Op::SrcMinusDst ? src - dst : dst - src);
                }
                out |= (s.mask >> i & 1 ? static_cast<u32>(r * 255.0f + 0.5f) : to >> (8 * i) & 255) << (8 * i);
            }
            to = out;
        }
    }
}

void Model::copy_out(const Surface& from, const Image& to) {
    ++copies;
    Stored& s = images_.at(to.id);
    for (u32 y = 0; y < from.h; ++y)
        for (u32 x = 0; x < from.w; ++x) s.texels[y * to.pitch + x] = __builtin_bswap32(pixel(from, x, y));
}

void Model::show(const Surface& from, u32 top, bool last) {
    pictures += last;
    shown.resize(std::size_t{kDisplayW} * kDisplayH);
    for (u32 y = 0; y < from.h && top + y < kDisplayH; ++y)
        for (u32 x = 0; x < kDisplayW; ++x) shown[(top + y) * kDisplayW + x] = pixel(from, x, y) | 0xFF000000;
}

} // namespace p3fes360::gpu

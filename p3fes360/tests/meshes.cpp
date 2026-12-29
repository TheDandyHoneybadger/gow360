// RenderWare's meshes by vectors (compat/meshes.cpp) against the decomp's model of the same programs, which was checked
// against VU1 itself: invented batches of the shapes the game's have.
#include "g3_model.h"
#include "meshes.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>

using namespace p3fes360;
using p3fes::vu1::VU1State;
namespace native = p3fes::native;

static std::mt19937 rng(11);
static float real(float lo, float hi) { return lo + (hi - lo) * static_cast<float>(rng() >> 8) / 16777216.0f; }
static u32 below(u32 n) { return rng() % n; }

static void put(VU1State& s, u32 quad, u32 lane, u32 v) {
    u8* p = s.data + quad * 16 + lane * 4;
    for (int k = 0; k < 4; ++k) p[k] = static_cast<u8>(v >> (8 * k));
}
static void put(VU1State& s, u32 quad, u32 lane, float f) {
    u32 v;
    std::memcpy(&v, &f, 4);
    put(s, quad, lane, v);
}
static void put(VU1State& s, u32 quad, float x, float y, float z, float w) { put(s, quad, 0, x), put(s, quad, 1, y), put(s, quad, 2, z), put(s, quad, 3, w); }

struct Shape {
    MeshProgram program;
    u32 n, flags;
    bool crossing, morph, fogged, flat;
    u32 lights;
};

// An object before a camera: a sphere of a radius of 1, `away` from it, its vertices along a strip.
static void invent(VU1State& s, const Shape& shape) {
    for (u32 q = 0; q < 1024; ++q)
        for (u32 l = 0; l < 4; ++l) put(s, q, l, real(-3, 3));
    const float away = shape.crossing ? real(0.5f, 1.8f) : real(6, 60), side = shape.crossing ? real(-2, 2) : real(-0.2f, 0.2f) * away;
    const float turn = real(0, 6.28f), c = std::cos(turn), n = std::sin(turn), near = 0.5f, far = 500;
    const bool parallel = shape.program == MeshProgram::SkinnedFlat;
    // The camera's rows: x and y in 0..w across the picture.
    const float zoom = parallel ? 0.2f : 0.9f;
    put(s, 0x3F0, c * zoom + (parallel ? 0 : n * 0.5f), parallel ? 0 : n * 0.5f, parallel ? 0.001f : 0, parallel ? n * 0.1f : n);
    put(s, 0x3F1, 0, -zoom * 1.3f, parallel ? 0.002f : 0, 0);
    put(s, 0x3F2, -n * zoom + (parallel ? 0 : c * 0.5f), parallel ? 0 : c * 0.5f, parallel ? 0.001f : 0, parallel ? c * 0.1f : c);
    put(s, 0x3F3, (parallel ? 0.5f + side * 0.01f : side * zoom + away * 0.5f), parallel ? 0.5f : away * 0.5f, parallel ? 0.4f : 0, parallel ? 2.0f : away);
    const float depth = static_cast<float>(shape.fogged ? 1 << 20 : 1 << 26);
    // z = middle.z + scale.z / w: nearer is larger.
    put(s, 0x3F6, 0, 0, parallel ? 100.0f : real(2, 8), parallel ? 1.2f : real(0, 8));
    put(s, 0x3F7, 640, 448, parallel ? 1000.0f : depth * near, 0);
    put(s, 0x3F8, 2048, 2048, 0, 0);
    put(s, 0x3F9, real(-1, 1), real(-1, 1), 0, 0);
    const u32 prim = (shape.flags & 4 ? 3u : 4u) | (shape.flat ? 0u : 8u) | 16u | (shape.fogged ? 32u : 0u) | (below(2) << 6);
    put(s, 0x3FA, 0, 0u), put(s, 0x3FA, 1, 0x30000000u | 1u << 14 | prim << 15), put(s, 0x3FA, 2, shape.fogged ? 0x412u : 0x512u), put(s, 0x3FA, 3, 0u);
    put(s, 0x3FB, real(0.1f, 1), real(0.1f, 1), real(0.1f, 1), 0.5f);
    put(s, 0x3FC, 1, 0, 1, shape.morph ? real(0.1f, 0.9f) : 0);
    // The guard band: 2048 pixels each way of the middle; near and far.
    if (parallel) {
        put(s, 0x3FD, 0, 1 / 2000.0f, shape.crossing ? -0.98f : 0, 0), put(s, 0x3FE, 0, 1 / 2000.0f, 0.5f, 0);
        if (shape.crossing) put(s, 0x3FD, 1, 1 / 90.0f);
    } else {
        put(s, 0x3FD, 0, 1 / (shape.crossing ? 900.0f : 2000.0f), -2 * near * far / (far - near), 0), put(s, 0x3FE, 0, 1 / 2000.0f, (far + near) / (far - near), 0);
    }
    put(s, 0x3FF, 0, shape.flags), put(s, 0x3FF, 2, parallel ? below(2) * 0x20u : below(3) == 0 ? 0u : below(2) ? 0x20u : 0x8000u - 0x20u);

    const u32 bones = 1 + below(20);
    for (u32 b = 0; b < bones; ++b) {
        const float a = real(-0.4f, 0.4f), x = std::cos(a), y = std::sin(a);
        put(s, 0x2B8 + b * 4, x, y, 0, 0), put(s, 0x2B9 + b * 4, -y, x, 0, 0), put(s, 0x2BA + b * 4, 0, 0, 1, 0);
        put(s, 0x2BB + b * 4, real(-0.1f, 0.1f), real(-0.1f, 0.1f), real(-0.1f, 0.1f), 1);
    }
    const u32 stride = shape.program == MeshProgram::Plain ? 4 : 5;
    s.top = below(2) ? 0 : 0x12;
    s.itop = shape.n;
    for (u32 i = 0; i < shape.n; ++i) {
        const u32 at = s.top + i * stride;
        const float a = static_cast<float>(i / 2) * 0.35f + 0.02f * real(0, 1), h = (i & 1 ? 0.35f : -0.35f) + 0.05f * static_cast<float>(i) / 10;
        const float r = std::sqrt(std::max(0.05f, 1 - std::min(h * h, 0.9f)));
        const float p[3] = {r * std::cos(a), h, r * std::sin(a)};
        put(s, at, p[0], p[1], p[2], 1);
        put(s, at + 1, real(0, 2), real(0, 2), real(0, 1), real(0, 1));
        for (u32 l = 0; l < 4; ++l) put(s, at + 2, l, below(256)), put(s, at + 3, l, static_cast<u32>(l < 3 ? static_cast<s32>(p[l] * 127) : 0));
        if (stride == 5) {
            const float w = below(3) ? real(0, 1) : 1;
            for (u32 l = 0; l < 4; ++l) {
                float f = l == 0 ? w : l == 1 ? 1 - w : 0;
                u32 v;
                std::memcpy(&v, &f, 4);
                // Of a weight that is not used only the bone's place is there.
                put(s, at + 4, l, (v & 0xFFFF0000u) | (f != 0 ? below(bones) * 4 : below(3) ? 0u : below(0x100)));
            }
        }
        if (shape.morph) {
            const u32 to = s.top + shape.n * stride + i;
            put(s, to, p[0] * 1.1f, p[1] * 1.1f, p[2], 1);
            for (u32 l = 0; l < 4; ++l) put(s, to + shape.n, l, static_cast<u32>(l < 3 ? static_cast<s32>(p[l] * 120) : 0));
        }
    }
    // Lights: the matrix that takes them to the object, then each.
    const float unit = 1;
    put(s, 0x3D0, c, 0, -n, 1 / unit), put(s, 0x3D1, 0, 1, 0, 0), put(s, 0x3D2, n, 0, c, 0), put(s, 0x3D3, 0.1f, 0.2f, -0.1f, unit);
    u32 at = 0x3D4;
    for (u32 k = 0; k < shape.lights; ++k) {
        static constexpr u32 kinds[] = {2, 1, 0x80, 0x81, 0x82};
        const u32 kind = kinds[k == 0 ? 0 : below(5)];
        const bool local = kind >= 0x80;
        for (u32 l = 0; l < 3; ++l) put(s, at, l, real(0, local ? 200.0f : 90.0f));
        put(s, at, 3, kind);
        const float a = real(0, 6.28f);
        if (kind == 1) put(s, at + 1, std::cos(a), 0.3f, std::sin(a), 0);
        if (local) put(s, at + 1, 3 * std::cos(a), real(-1, 1), 3 * std::sin(a), real(2, 6));
        if (kind > 0x80) put(s, at + 2, std::cos(a), 0, std::sin(a), real(-0.99f, -0.3f));
        at += kind == 2 ? 1 : kind <= 0x80 ? 2 : 3;
    }
    put(s, at, 3, 0u);
}

struct Triangle {
    std::array<const native::G3OutVertex*, 3> v;
};
static double twice_area(const Triangle& t) {
    const auto& a = t.v[0]->xyzw;
    const auto &b = t.v[1]->xyzw, &c = t.v[2]->xyzw;
    return (double(b[0]) - a[0]) * (double(c[1]) - a[1]) - (double(c[0]) - a[0]) * (double(b[1]) - a[1]);
}

int main(int argc, char** argv) {
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 4000;
    auto s = std::make_unique<VU1State>(), before = std::make_unique<VU1State>();
    Mesh made;
    const auto work = mesh_work();
    native::G3Batch told;
    told.clip_in_model = true;
    unsigned batches = 0, clipped = 0, drawn = 0, slivers = 0, wrong = 0, refused = 0;
    int worst_place = 0, worst_colour = 0, worst_fog = 0;
    double worst_depth = 0, worst_texture = 0;
    std::array<unsigned, 32> kinds{};
    for (int round = 0; round < rounds; ++round) {
        Shape shape{};
        shape.program = static_cast<MeshProgram>(1 + below(3));
        const bool parallel = shape.program == MeshProgram::SkinnedFlat;
        static constexpr u32 kFlags[] = {10, 3, 0, 1, 4, 5, 2, 6, 7};
        shape.flags = kFlags[below(11) % 9];
        shape.fogged = shape.flags & 1 || (parallel && below(2)) || ((shape.flags & 8) && below(2));
        shape.crossing = (shape.flags & 2) && below(2) && !(parallel && (shape.flags & 8));
        shape.morph = below(4) == 0;
        shape.flat = below(8) == 0;
        shape.lights = below(5);
        shape.n = 3 + below(shape.program == MeshProgram::Plain ? (shape.morph ? 62 : 110) : (shape.morph ? 58 : 80));
        if (shape.flags & 4) shape.n = shape.n / 3 * 3;
        invent(*s, shape);
        const auto prog = static_cast<native::G3Prog>(shape.program);
        *before = *s;
        native::g3_init(prog, *before);
        mesh_begin(shape.program, *s);
        if (std::memcmp(s->vf, before->vf, sizeof s->vf) || std::memcmp(s->vi, before->vi, sizeof s->vi) || std::memcmp(s->data, before->data, sizeof s->data)) {
            if (++wrong < 5) std::printf("round %d: the start differs\n", round);
        }
        const bool can = native::g3_model(prog, *before, told), did = mesh_batch(shape.program, *s, *work, made);
        if (can != did) {
            ++refused;
            if (++wrong < 5) std::printf("round %d: program %d flags %u n %u: %d by the model, %d here\n", round, int(shape.program), shape.flags, shape.n, can, did);
            continue;
        }
        if (!did) continue;
        ++batches, clipped += told.explicit_tris;
        std::vector<Triangle> want;
        if (told.explicit_tris) {
            for (std::size_t i = 0; i + 2 < told.tris.size(); i += 3) want.push_back({{&told.v[told.tris[i]], &told.v[told.tris[i + 1]], &told.v[told.tris[i + 2]]}});
        } else if (!told.culled_all) {
            for (u32 i = 2; i < shape.n; i += shape.flags & 4 ? 3 : 1)
                if (!(told.v[i].xyzw[3] & 0x8000)) want.push_back({{&told.v[i - 2], &told.v[i - 1], &told.v[i]}});
        }
        ++kinds[(static_cast<u32>(shape.program) - 1) * 9 + (shape.flags == 10 ? 8 : shape.flags)] ;
        // The same triangles in the same order, but for those next to nothing in size.
        const auto apart = [&](const Triangle& t, const u16* c) {
            int d = 0;
            for (int k = 0; k < 3; ++k)
                for (int l = 0; l < 2; ++l) d = std::max(d, std::abs((t.v[k]->xyzw[l] & 0xFFFF) - made.v[c[k]].place[l]));
            return d;
        };
        std::size_t i = 0, j = 0;
        while (i < want.size() || j < made.corners.size()) {
            const bool both = i < want.size() && j < made.corners.size();
            if (both && apart(want[i], &made.corners[j]) <= 16) {
                for (int k = 0; k < 3; ++k) {
                    const native::G3OutVertex& a = *want[i].v[k];
                    const MeshVertex& b = made.v[made.corners[j + k]];
                    for (int l = 0; l < 2; ++l) worst_place = std::max(worst_place, std::abs((a.xyzw[l] & 0xFFFF) - b.place[l]));
                    const double z = shape.fogged ? (a.xyzw[2] >> 4) & 0xFFFFFF : a.xyzw[2];
                    worst_depth = std::max(worst_depth, (std::fabs(z - b.place[2]) - 1) / std::max(1000.0, std::fabs(z)));  // cut to whole numbers: one apart is nothing
                    if (shape.fogged) worst_fog = std::max(worst_fog, std::abs((a.xyzw[3] >> 4 & 0xFF) - b.place[3]));
                    for (int l = 0; l < 4; ++l) {
                        const int d = std::abs((a.rgba[l] & 255) - static_cast<int>(b.color >> (8 * l) & 255));
                        worst_colour = std::max(worst_colour, std::min(d, 256 - d));
                    }
                    const double size = std::fabs(a.q) + 1e-6;
                    worst_texture = std::max({worst_texture, std::fabs(a.q - b.q) / size, std::fabs(a.s - b.s) / size, std::fabs(a.t - b.t) / size});
                }
                ++drawn, ++i, j += 3;
                continue;
            }
            // Not the same: the one that comes later on the other side too is not the extra one.
            bool later = false;
            for (std::size_t k = j; both && !later && k < made.corners.size(); k += 3) later = apart(want[i], &made.corners[k]) <= 16;
            const bool extra = i >= want.size() || later;
            double area;
            if (extra) {
                const u16* c = &made.corners[j];
                const auto &a = made.v[c[0]].place, &b = made.v[c[1]].place, &d = made.v[c[2]].place;
                area = (double(b[0]) - a[0]) * (double(d[1]) - a[1]) - (double(d[0]) - a[0]) * (double(b[1]) - a[1]);
                j += 3;
            } else {
                area = twice_area(want[i++]);
            }
            ++slivers;
            if (std::fabs(area) >= 300 * 16 && ++wrong < 5)
                std::printf("round %d: program %d flags %u n %u: a triangle %s, %g large\n", round, int(shape.program), shape.flags, shape.n, extra ? "should not be there" : "is not drawn", area);
        }
        // The kept state.
        mesh_end(shape.program, *s);
        if (s->tpc != native::g3_end_tpc(prog) || s->vi[15] * 8u != native::g3_batch_pc(prog)) ++wrong;
    }
    std::printf("%u batches, %u of them clipped, %u triangles; apart by %d sixteenths, %d of colour, %d of fog, %.2g of depth, %.2g of the texture's place; %u slivers in one only\n",
                batches, clipped, drawn, worst_place, worst_colour, worst_fog, worst_depth, worst_texture, slivers);
    std::printf("batches by program and kind:");
    for (int k = 0; k < 27; ++k) std::printf("%s%u", k % 9 ? " " : " | ", kinds[k]);
    std::printf("\n");
    const bool good = !wrong && batches * 10 > static_cast<unsigned>(rounds) * 9 && drawn > static_cast<unsigned>(rounds) * 5 && worst_place <= 2 && worst_colour <= 1 && worst_fog <= 1 &&
                      worst_depth < 2e-5 && worst_texture < 2e-5 && slivers * 200 < drawn;
    std::printf(good ? "ok\n" : "FAILED (%u wrong)\n", wrong);
    return good ? 0 : 1;
}

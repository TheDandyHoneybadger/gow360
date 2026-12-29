// Runs the hand-written program of tests/vu1_programs.cpp, compiled and interpreted: vu1_bench DUMP [ROUNDS]. Prints the
// time base's ticks per pair and the largest difference between the two results. Under qemu with -icount shift=1 a tick
// is an instruction (512 MHz against 2 ns), which is how the compiled code is measured: tests/xenon/run.py --icount.
#include "p3fes/vu1/vu1_interp.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <random>
#include <vector>

using namespace p3fes;
using namespace p3fes::vu1;

static unsigned long long ticks() {
#if defined(_ARCH_PPC)
    unsigned hi, lo, again;
    do __asm__ volatile("mftbu %0\n\tmftb %1\n\tmftbu %2" : "=r"(hi), "=r"(lo), "=r"(again));
    while (hi != again);
    return (unsigned long long)hi << 32 | lo;
#else
    return static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

struct Nowhere : IGifSink {
    void kick(std::span<const u128>) override {}
};

static constexpr u32 kIn = 40, kBones = 400, kOut = 600, kVertices = 60;
static void put(VU1State& s, u32 qword, u32 lane, u32 v) {
    u8* p = s.data + qword * 16 + lane * 4;
    for (int k = 0; k < 4; ++k) p[k] = static_cast<u8>(v >> (8 * k));
}
static u32 get(const VU1State& s, u32 qword, u32 lane) {
    const u8* p = s.data + qword * 16 + lane * 4;
    return p[0] | p[1] << 8 | p[2] << 16 | static_cast<u32>(p[3]) << 24;
}
static u32 f(float v) {
    u32 r;
    std::memcpy(&r, &v, 4);
    return r;
}

static void fill(VU1State& s, bool garbage) {
    std::mt19937 g(5);
    const auto r = [&](float lo, float hi) { return f(lo + (hi - lo) * static_cast<float>(g() % 65536) / 65536.0f); };
    const float projection[4][4] = {{1.2f, 0, 0, 0}, {0, -1.6f, 0, 0}, {0, 0, 1.001f, 1}, {0, 0, -1, 0}};
    for (u32 q = 0; q < 4; ++q)
        for (u32 l = 0; l < 4; ++l) put(s, q, l, f(projection[q][l]));
    for (u32 l = 0; l < 4; ++l) put(s, 4, l, f(l < 2 ? 320.0f : 4000.0f)), put(s, 5, l, f(2048.0f)), put(s, 12, l, f(20.0f));
    for (u32 q = 6; q < 12; ++q)
        for (u32 l = 0; l < 4; ++l) put(s, q, l, q < 9 ? r(-1, 1) : r(10, 100));
    for (u32 b = 0; b < 20; ++b)
        for (u32 q = 0; q < 4; ++q)
            for (u32 l = 0; l < 4; ++l)
                put(s, kBones + b * 4 + q, l, garbage && b >= 16 ? 0xFFFFFFFFu : q == 3 ? (l == 3 ? f(1) : l == 2 ? r(5, 6) : r(-1, 1)) : l == 3 ? 0 : r(-0.7f, 0.7f));
    for (u32 v = 0; v < kVertices; ++v) {
        const u32 at = kIn + v * 5;
        const bool two = v % 3 != 0;  // only two bones: the others' weights are zero and their rows what was there
        for (u32 l = 0; l < 3; ++l) put(s, at, l, r(-1, 1)), put(s, at + 1, l, r(-1, 1)), put(s, at + 2, l, r(0, 1));
        put(s, at, 3, f(1)), put(s, at + 2, 2, f(1));
        for (u32 l = 0; l < 4; ++l) {
            put(s, at + 3, l, f(two ? (l < 2 ? 0.5f : 0.0f) : 0.25f));
            put(s, at + 4, l, kBones + 4 * (two && l >= 2 ? 16 + g() % 4 : g() % 16));
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::FILE* in = std::fopen(argv[1], "rb");
    if (!in) return std::printf("no %s\n", argv[1]), 1;
    std::vector<u8> code(16384);
    code.resize(std::fread(code.data(), 1, code.size(), in));
    std::fclose(in);
    const int rounds = argc > 2 ? std::atoi(argv[2]) : 20;
    for (const bool garbage : {false, true}) {
        auto made = std::make_unique<VU1Interpreter>(), told = std::make_unique<VU1Interpreter>();
        Nowhere sink;
        u64 pairs = 0;
        unsigned long long spent = 0;
        for (int k = 0; k < 2; ++k) {
            VU1Interpreter& vu = k ? *made : *told;
            vu.set_sink(&sink);
            vu.reset();
            vu.load_micro(0, code);
            vu.set_mode(k ? VU1Mode::Aot : VU1Mode::Interp);
            fill(vu.state(), garbage);
            for (int n = 0; n < (k ? rounds + 2 : 1); ++n) {
                vu.state().vi[10] = kIn, vu.state().vi[2] = kOut, vu.state().vi[3] = kIn + 5 * kVertices;
                vu.state().status |= 0xC0u;
                const auto before = ticks();
                const RunResult r = vu.mscal(0);
                if (k && n >= 2) spent += ticks() - before, pairs += r.steps;
            }
        }
        double worst = 0;
        int words = 0, flags = 0;
        for (u32 v = 0; v < kVertices; ++v)
            for (u32 q = 0; q < 3; ++q)
                for (u32 l = 0; l < 4; ++l) {
                    const u32 a = get(made->state(), kOut + v * 3 + q, l), b = get(told->state(), kOut + v * 3 + q, l);
                    if (q == 2 && l == 3) flags += a != b && (a == 0x7FFF || b == 0x7FFF);
                    else if (q) worst = std::max(worst, std::fabs(static_cast<double>(static_cast<int>(a)) - static_cast<int>(b)) / (q == 2 && l == 2 ? 16.0 : 1.0));
                    words += a != b;
                }
        const VU1AotStats& t = made->aot_stats();
        std::printf("%s: %llu pairs, %.2f ticks a pair; %d words differ, by %g at most, %d clip flags\n", garbage ? "unused bones garbage" : "all bones good",
                    static_cast<unsigned long long>(pairs), static_cast<double>(spent) / static_cast<double>(pairs), words, worst, flags);
        (void)t;
    }
    return 0;
}

#include "ahead.h"

#include "p3fes360/registers.h"

#include <chrono>
#include <memory>
#include <vector>

using namespace p3fes;
using namespace p3fes::vu1;

namespace p3fes360 {
namespace {
// By their addresses in the game's file, those that a long evening of it used, in that order. The rest when VU1 has them.
constexpr u32 kFirst[] = {0x5cd98c, 0x74b11c, 0x756e8c, 0x6b8d4c, 0x7634ac, 0x6b5e9c, 0x6d6c0c, 0x6c294c,
                          0x6ef13c, 0x5ccb6c, 0x6e9f2c, 0x6d16dc, 0x74147c, 0x5cb8ec, 0x7671ec};

struct Nobody : AotHost {
    void xgkick(u32) override {}
};

struct Ahead {
    std::vector<u32> next = std::vector<u32>(aot_program_count(), 0);  // of each program, the pair to go on at
    std::vector<std::size_t> order;
    std::size_t at = 0;
    std::unique_ptr<VU1State> nothing = std::make_unique<VU1State>();
    Nobody host;
    Ahead() {
        for (const u32 va : kFirst)
            for (std::size_t k = 0; k < next.size(); ++k)
                if (aot_programs()[k].code_va == va) order.push_back(k);
    }
    bool left(std::size_t k) const { return next[k] < aot_programs()[k].pairs; }
};
std::atomic<u32> g_programs{0}, g_ms{0};
} // namespace

__attribute__((noinline)) void nothing_of(const AotProgram& p, VU1State& s, AotHost& host, u32 pc, AotResult& r) {
    AotResult* volatile to = &r;  // not in a register meanwhile
    const AotResult got = p.fn(s, host, pc, 0);
    P3FES360_VECTORS_LOST();
    *to = got;
}

bool translate_ahead() {
    static Ahead a;
    std::size_t k = a.next.size();
    if (const AotProgram* wanted = g_vu1_wanted.load(std::memory_order_relaxed)) k = static_cast<std::size_t>(wanted - aot_programs());
    if (k >= a.next.size() || !a.left(k)) {
        while (a.at < a.order.size() && !a.left(a.order[a.at])) ++a.at;
        if (a.at == a.order.size()) return false;
        k = a.order[a.at];
    }
    const AotProgram& p = aot_programs()[k];
    const auto t0 = std::chrono::steady_clock::now();
    static u32 us = 0;
    // With no step to take, a program has the blocks at that pair called, which return at once (prepare.py: ready).
    for (u32 n = 0; n < 16 && a.left(k); ++n) {
        AotResult r;
        nothing_of(p, *a.nothing, a.host, a.next[k]++ * 8u, r);
    }
    us += static_cast<u32>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    g_ms.store(us / 1000, std::memory_order_relaxed);
    if (!a.left(k)) g_programs.fetch_add(1, std::memory_order_relaxed);
    return true;
}

std::string translated_ahead() {
    const u32 n = g_programs.load(std::memory_order_relaxed);
    return n ? std::to_string(n) + " programs made ready ahead in " + std::to_string(g_ms.load(std::memory_order_relaxed)) + " ms" : std::string();
}
} // namespace p3fes360

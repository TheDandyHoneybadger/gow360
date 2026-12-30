#include "ahead.h"

#include "p3fes360/registers.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <vector>

using namespace p3fes;
using namespace p3fes::vu1;

namespace p3fes360 {
namespace {
// By their addresses in the game's file, those that a long evening of it used, in that order. The rest after the game's functions, or when VU1 has them.
constexpr u32 kFirst[] = {0x5cd98c, 0x74b11c, 0x756e8c, 0x6b8d4c, 0x7634ac, 0x6b5e9c, 0x6d6c0c, 0x6c294c,
                          0x6ef13c, 0x5ccb6c, 0x6e9f2c, 0x6d16dc, 0x74147c, 0x5cb8ec, 0x7671ec};

struct Nobody : AotHost {
    void xgkick(u32) override {}
};

struct Ahead {
    std::vector<u32> next = std::vector<u32>(aot_program_count(), 0);  // of each program, the pair to go on at
    std::vector<std::size_t> order;
    std::size_t at = 0, first = 0;  // the next of `order`, and how many come before the game's functions
    std::unique_ptr<VU1State> nothing = std::make_unique<VU1State>();
    Nobody host;
    Ahead() {
        for (const u32 va : kFirst)
            for (std::size_t k = 0; k < next.size(); ++k)
                if (aot_programs()[k].code_va == va) order.push_back(k);
        first = order.size();
        for (std::size_t k = 0; k < next.size(); ++k)
            if (std::find(std::begin(kFirst), std::end(kFirst), aot_programs()[k].code_va) == std::end(kFirst)) order.push_back(k);
    }
    bool left(std::size_t k) const { return next[k] < aot_programs()[k].pairs; }
};
std::atomic<u32> g_programs{0}, g_ms{0}, g_functions{0}, g_functions_ms{0};
u64 now_us() { return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }

// The game's functions, the largest first, as those hold it up the longest.
bool functions_ahead() {
    static std::vector<CallableAhead> order = [] {
        const std::span<const CallableAhead> all = callable_ahead();
        std::vector<CallableAhead> v(all.begin(), all.end());
        std::sort(v.begin(), v.end(), [](const CallableAhead& a, const CallableAhead& b) { return a.size > b.size; });
        return v;
    }();
    static std::size_t at = 0;
    static u64 us = 0;
    if (at == order.size()) return false;
    const u64 t0 = now_us();
    u64 t = t0;
    while (at < order.size() && t - t0 < 2000) {
        order[at++].fn(nullptr);
        t = now_us();
    }
    us += t - t0;
    g_functions_ms.store(static_cast<u32>(us / 1000), std::memory_order_relaxed);
    g_functions.store(static_cast<u32>(at), std::memory_order_relaxed);
    return at < order.size();
}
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
        if (a.at >= a.first && functions_ahead()) return true;
        if (a.at == a.order.size()) return false;
        k = a.order[a.at];
    }
    const AotProgram& p = aot_programs()[k];
    const u64 t0 = now_us();
    static u64 us = 0;
    // With no step to take, a program has the blocks at that pair called, which return at once (prepare.py: ready).
    for (u32 n = 0; n < 16 && a.left(k); ++n) {
        AotResult r;
        nothing_of(p, *a.nothing, a.host, a.next[k]++ * 8u, r);
    }
    us += now_us() - t0;
    g_ms.store(static_cast<u32>(us / 1000), std::memory_order_relaxed);
    if (!a.left(k)) g_programs.fetch_add(1, std::memory_order_relaxed);
    return true;
}

std::string translated_ahead() {
    const auto told = [](const std::atomic<u32>& n, const char* what, const std::atomic<u32>& ms) {
        const u32 k = n.load(std::memory_order_relaxed);
        return k ? std::to_string(k) + what + std::to_string(ms.load(std::memory_order_relaxed)) + " ms" : std::string();
    };
    const std::string programs = told(g_programs, " programs made ready ahead in ", g_ms), functions = told(g_functions, " functions of the game in ", g_functions_ms);
    return programs + (programs.empty() || functions.empty() ? "" : ", ") + functions;
}
} // namespace p3fes360

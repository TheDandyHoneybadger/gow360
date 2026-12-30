// Runs every function of the game once per seed on a pseudo-random machine and prints one line for each: how it ended
// and hashes of the registers, of the memory it wrote and of what it asked of the hardware. The state is a function of
// the seed and the address alone, so two hosts must print the same text:
//   game_diff [seeds] [part parts]
//
// Only the CPU, memory and VU0 model run. System calls and hardware reads answer with noise; a function that traps,
// jumps nowhere or runs out of its cycle budget stops there, which is a result like any other.
#include "functions.h"
#include "vu1/ahead.h"
#include "p3fes/ee_memory.h"
#include "p3fes/hle/hw_bus.h"
#include "p3fes/rt/rt_adapter.h"
#include "p3fes/rt_hooks.h"

#include <algorithm>
#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#ifndef __XSDK__
#include <pthread.h>
#include <sys/mman.h>
#endif

using namespace p3fes;

namespace {

constexpr u64 kBudget = 30'000;
constexpr std::size_t kPage = 4096;

u64 mix(u64 x) {
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
struct Hash {
    u64 h = 0xCBF29CE484222325ull;
    void add(u64 v) { h = mix(h ^ v) + 0x9E3779B97F4A7C15ull; }
    void bytes(const u8* p, std::size_t n) {
        for (std::size_t i = 0; i < n; i += 8) {
            u64 v = 0;
            for (unsigned k = 0; k < 8; ++k) v |= static_cast<u64>(p[i + k]) << (8 * k);
            add(v);
        }
    }
};

// A word as game data tends to be: pointers, small numbers, floats, code addresses, noise.
u32 plausible(u64 r) {
    const u32 v = static_cast<u32>(r >> 16);
    switch (r % 16) {
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: return 0x00600000u + (v % 0x01900000u & ~15u);
    case 7: case 8: return v % 4;
    case 9: return v % 300;
    case 10: case 11: case 12: {
        static constexpr float kScale[4] = {1.0f, 0.001f, 100.0f, -10.0f};
        const float f = static_cast<float>(v % 4096) / 1024.0f * kScale[(r >> 8) % 4];
        u32 b;
        std::memcpy(&b, &f, 4);
        return b;
    }
    case 13: return p3fes360::kFunctions[v % p3fes360::kFunctionCount].va;
    case 14: return 0u - v % 16;
    default: return v;
    }
}

#ifdef __XSDK__  // no signals and no page protection: the written pages are found by comparing all of RAM
using sigjmp_buf = jmp_buf;
#define sigsetjmp(out, mask) setjmp(out)
#define siglongjmp longjmp
#endif
sigjmp_buf g_out;
char g_why[64];
[[noreturn]] void leave(const char* why, u32 at) {
    std::snprintf(g_why, sizeof g_why, "%s@%08x", why, at);
    siglongjmp(g_out, 1);
}

class Machine final : public RtHooks, public hle::HwBus {
public:
    u64 seed = 0;
    Hash io;

    void syscall(EEContext& c, u32) override {
        for (unsigned r = 3; r < 8; ++r) io.add(c.gpr[r].u64[0]);
        c.gpr[2].u64[0] = static_cast<u64>(static_cast<s64>(static_cast<s32>(noise() % 64)));
    }
    void check_events(EEContext& c) override {
        if (c.cycles >= kBudget) leave("budget", 0);
    }
    const u64* deadline_ptr() const override { return &deadline_; }
    HwBus& bus() override { return *this; }
    void trap(EEContext&, u32 pc, u32, u32) override { leave("trap", pc); }
    [[noreturn]] void fatal(EEContext&, u32 pc, const char* what) override {
        static const bool say = std::getenv("GAME_DIFF_SAY") != nullptr;
        if (say) std::fprintf(stderr, "%s\n", what);
        leave("fatal", pc);
    }
    void vu_control_write(EEContext&, u32 r, u32 v) override { io.add(r), io.add(v); }

    void map(u32, u32, hle::HwDevice*) override {}
    void set_dma_handler(unsigned, hle::DmaChannelHandler*) override {}
    void raise_intc(unsigned) override {}
    void dma_complete(unsigned) override {}
    const hle::Timebase& time() const override { return time_; }
    u8 read8(u32 a) override { return static_cast<u8>(in(a)); }
    u16 read16(u32 a) override { return static_cast<u16>(in(a)); }
    u32 read32(u32 a) override { return static_cast<u32>(in(a)); }
    u64 read64(u32 a) override { return in(a); }
    u128 read128(u32 a) override {
        u128 q{};
        q.u64[0] = in(a);
        q.u64[1] = in(a + 8);
        return q;
    }
    void write8(u32 a, u8 v) override { out(a, v); }
    void write16(u32 a, u16 v) override { out(a, v); }
    void write32(u32 a, u32 v) override { out(a, v); }
    void write64(u32 a, u64 v) override { out(a, v); }
    void write128(u32 a, const u128& v) override { out(a, v.u64[0]), out(a + 8, v.u64[1]); }

private:
    u64 noise() { return mix(seed += 0x9E3779B97F4A7C15ull); }
    // Mostly zero: the game polls busy bits.
    u64 in(u32 a) {
        io.add(a);
        const u64 r = noise();
        return r % 4 ? 0 : r >> 8;
    }
    void out(u32 a, u64 v) { io.add(a), io.add(v); }
    u64 deadline_ = kBudget;
    hle::Timebase time_{};
};

// A word of the initial RAM: mostly something that can be followed, or runs would end at their second load.
u32 ram_word(u64 r) {
    const u64 q = r >> 8;
    switch (r % 32) {
    case 0: return plausible(15 + 16 * q);           // noise
    case 1: case 2: return plausible(10 + 16 * q);   // float
    case 3: return plausible(13 + 16 * q);           // code
    case 4: return plausible(9 + 16 * q);            // number
    case 5: case 6: case 7: case 8: return 0;
    case 9: case 10: case 11: return static_cast<u32>(q % 64) * 4;
    default: return plausible(16 * q);               // pointer
    }
}

// What an indirect call to something that is no function does.
void no_function(EEContext& c) {
    c.cycles += 8;
    if (c.cycles >= kBudget) leave("budget", 0);
    c.gpr[2].u64[0] = c.gpr[4].u64[0] & 0x01FFFFF0u;
}

// Main RAM is write-protected; the first write to a page notes it and lets it through.
u8* g_ram;
u8 *g_lo, *g_hi;  // the whole pages inside main RAM
std::vector<u8> g_pristine;
std::vector<u32> g_dirty;

#ifdef __XSDK__
void watch_writes() {}
void protect(u8*, std::size_t) {}
void find_dirty(std::size_t head) {
    const std::size_t pages = static_cast<std::size_t>(g_hi - g_lo) / kPage;
    for (std::size_t p = 0; p < pages; ++p) {
        const auto* a = reinterpret_cast<const u64*>(g_lo + p * kPage);
        const auto* b = reinterpret_cast<const u64*>(g_pristine.data() + head + p * kPage);
        u64 d = 0;
        for (std::size_t i = 0; i < kPage / 8; i += 4) d |= (a[i] ^ b[i]) | (a[i + 1] ^ b[i + 1]) | (a[i + 2] ^ b[i + 2]) | (a[i + 3] ^ b[i + 3]);
        if (d) g_dirty.push_back(static_cast<u32>(p));
    }
}
#else
void on_segv(int, siginfo_t* si, void*) {
    auto* p = static_cast<u8*>(si->si_addr);
    if (p >= g_lo && p < g_hi) {
        const std::size_t page = static_cast<std::size_t>(p - g_lo) / kPage;
        g_dirty.push_back(static_cast<u32>(page));
        mprotect(g_lo + page * kPage, kPage, PROT_READ | PROT_WRITE);
        return;
    }
    leave("host-fault", 0);
}

void watch_writes() {
    stack_t alt{};
    alt.ss_size = 1 << 16;
    alt.ss_sp = std::malloc(alt.ss_size);
    sigaltstack(&alt, nullptr);
    struct sigaction sa{};
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
}
void protect(u8* p, std::size_t n) { mprotect(p, n, PROT_READ); }
// The fault handler noted them. A page written with what it held is not one that changed.
void find_dirty(std::size_t head) {
    std::sort(g_dirty.begin(), g_dirty.end());
    std::erase_if(g_dirty, [&](u32 p) {
        u8* at = g_lo + p * kPage;
        if (std::memcmp(at, g_pristine.data() + head + p * kPage, kPage) != 0) return false;
        protect(at, kPage);
        return true;
    });
}
#endif

int g_seeds = 1, g_part = 0, g_parts = 1;

void* run(void*) {
    watch_writes();
    static EEMemory mem;
    static EEContext ctx;
    static Machine m;
    constexpr std::size_t kRam = EEMemory::kMainRamSize;
    g_ram = mem.main_ram();
    for (std::size_t i = 0; i < kRam; i += 4) {
        const u32 v = ram_word(mix(i * 0x9E3779B97F4A7C15ull + 1));
        for (unsigned k = 0; k < 4; ++k) g_ram[i + k] = static_cast<u8>(v >> (8 * k));
    }
    g_pristine.assign(g_ram, g_ram + kRam);
    const auto base = reinterpret_cast<std::uintptr_t>(g_ram);
    g_lo = g_ram + ((kPage - base % kPage) % kPage);
    g_hi = g_ram + (kRam - (base + kRam) % kPage);
    const std::size_t head = static_cast<std::size_t>(g_lo - g_ram), tail = static_cast<std::size_t>(g_ram + kRam - g_hi);
    if (head || tail) std::fprintf(stderr, "note: %zu + %zu bytes at the ends of RAM are not compared\n", head, tail);
    protect(g_lo, static_cast<std::size_t>(g_hi - g_lo));
    set_hooks(&m);
    p3fes360::g_not_a_function = no_function;
    rt::bind_context(&ctx);

    for (std::size_t f = 0; f < p3fes360::kFunctionCount; ++f) {
        if (static_cast<int>(f % static_cast<std::size_t>(g_parts)) != g_part) continue;
        const auto& fn = p3fes360::kFunctions[f];
        for (int s = 0; s < g_seeds; ++s) {
            u64 r = mix(fn.va * 1000003ull + static_cast<u64>(s));
            auto next = [&] { return mix(r += 0x9E3779B97F4A7C15ull); };
            ctx = EEContext{};
            ctx.memory = &mem;
            for (unsigned i = 1; i < 32; ++i) {
                ctx.gpr[i].u64[0] = static_cast<u64>(static_cast<s64>(static_cast<s32>(plausible(next()))));
                ctx.gpr[i].u64[1] = next();
            }
            // A quarter of the runs get pointers, or numbers, in all of $a0..$t3.
            for (unsigned i = 4; i < 12 && s % 4 < 2; ++i) ctx.gpr[i].u64[0] = plausible((s % 4 ? 7 + 16 * (next() >> 8) : 16 * (next() >> 8)));
            ctx.gpr[28].u64[0] = 0x7D2CF0u;    // $gp, as in the game
            ctx.gpr[29].u64[0] = 0x01FF0000u;  // $sp
            for (u32& v : ctx.fpr) v = plausible(10 + 16 * (next() >> 8));
            for (unsigned i = 1; i < 32; ++i)
                for (u32& v : ctx.vu0.vf[i]) v = plausible(10 + 16 * (next() >> 8));
            u8* spr = mem.scratchpad();
            for (u32 i = 0; i < EEMemory::kScratchpadSize; ++i) spr[i] = g_pristine[0x100000 + i];
            m.seed = next();
            m.io = {};
            g_dirty.clear();
            std::strcpy(g_why, "return");
            if (sigsetjmp(g_out, 1) == 0) fn.fn(ctx);

            find_dirty(head);
            Hash regs, ram;
            for (const u128& q : ctx.gpr) regs.add(q.u64[0]), regs.add(q.u64[1]);
            regs.add(ctx.hi.u64[0]), regs.add(ctx.hi.u64[1]), regs.add(ctx.lo.u64[0]), regs.add(ctx.lo.u64[1]);
            regs.add(ctx.sa), regs.add(ctx.cycles), regs.add(ctx.acc), regs.add(ctx.fcr31);
            for (u32 v : ctx.fpr) regs.add(v);
            for (const auto& v : ctx.vu0.vf) for (u32 w : v) regs.add(w);
            for (u32 w : ctx.vu0.acc) regs.add(w);
            regs.add(ctx.vu0.q), regs.add(ctx.vu0.clip);  // not MAC and STATUS: the game never reads them, and compat/vu0.cpp keeps none
            for (u32 page : g_dirty) {
                u8* p = g_lo + page * kPage;
                ram.add(page), ram.bytes(p, kPage);
                std::memcpy(p, g_pristine.data() + head + page * kPage, kPage);
                protect(p, kPage);
            }
            std::memcpy(g_ram, g_pristine.data(), head);
            std::memcpy(g_hi, g_pristine.data() + kRam - tail, tail);
            ram.bytes(spr, EEMemory::kScratchpadSize);
            std::printf("%08x %s %d %s cyc=%llu regs=%016llx ram=%016llx io=%016llx\n", fn.va, fn.name, s, g_why,
                        static_cast<unsigned long long>(ctx.cycles), static_cast<unsigned long long>(regs.h),
                        static_cast<unsigned long long>(ram.h), static_cast<unsigned long long>(m.io.h));
        }
    }
    std::fflush(stdout);
    return nullptr;
}

} // namespace

int main(int argc, char** argv) {
    // As the console's thread does it (compat/vu1/ahead.cpp): none of them may do a thing, or the lines below change.
    std::size_t ahead = 0;
    for (const p3fes360::CallableAhead& f : p3fes360::callable_ahead()) f.fn(nullptr), ahead += f.size;
    // Xenia makes 4.4 bytes of one, and has room for 256 MB of all it ever translates (compat/vu1/ahead.cpp).
    if (ahead * 4 * 44 / 10 > std::size_t{80} << 20) return std::fprintf(stderr, "%u instructions are too many to make ready ahead\n", static_cast<unsigned>(ahead)), 1;
    if (const std::size_t n = p3fes360::callable_ahead().size()) std::fprintf(stderr, "%u functions return at once without a context\n", static_cast<unsigned>(n));
    if (argc > 1) g_seeds = std::atoi(argv[1]);
    if (argc > 3) g_part = std::atoi(argv[2]), g_parts = std::atoi(argv[3]);
#ifdef __XSDK__
    run(nullptr);  // on the 256 MB the stand-in kernel gives the first thread (tests/xenon)
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, std::size_t{256} << 20);  // the game recurses on random data
    pthread_t t;
    if (pthread_create(&t, &attr, run, nullptr) != 0) return std::perror("pthread_create"), 1;
    pthread_join(t, nullptr);
#endif
}

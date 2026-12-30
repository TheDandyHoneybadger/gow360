// Reads by the disc's own thread (compat/disc_async.cpp), through the IOP as the game asks for them: from a disc that takes
// its time the machine is never held up beyond what it has to spare, and gets the same bytes as from one that does not.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "p3fes/hle/cdvd.h"
#include "p3fes360/disc_async.h"
#include "sif_harness.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace p3fes;
using namespace p3fes::test;
using Clock = std::chrono::steady_clock;

namespace {

constexpr u32 kNcmdSend = 0x00780C80, kRdData = 0x00781C80, kReadPos = 0x00781D40, kReadIntr = 0x0050F8A8, kBuffer = 0x00A00000;

double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

struct SlowDisc final : hle::DiscSource {
    std::atomic<int> reads{0}, looked{0};
    int ms;
    hle::DiscIdentity id;
    explicit SlowDisc(int each) : ms(each) { id.sectors = 100'000; }
    static u8 byte(u32 lsn, u32 i) { return static_cast<u8>((lsn * 31 + i * 7 + i / 256) ^ 0x5A); }
    hle::Result<std::size_t> read_sectors(u32 lsn, u32 count, std::span<std::byte> to) override {
        ++reads;
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        for (u32 i = 0; i < count * 2048; ++i) to[i] = static_cast<std::byte>(byte(lsn + i / 2048, i % 2048));
        return std::size_t{count} * 2048;
    }
    u32 sector_count() const override { return id.sectors; }
    const hle::DiscIdentity& identity() const override { return id; }
    hle::Result<std::optional<hle::DiscFile>> find_file(std::string_view name) override {
        ++looked;
        if (name != "\\DATA.CVM;1") return std::optional<hle::DiscFile>{};
        return std::optional<hle::DiscFile>{hle::DiscFile{123, 456, "DATA.CVM;1", {}}};
    }
};

struct Game {
    EeSide e;
    u32 n;
    int ends = 0;
    explicit Game(hle::DiscSource* disc) : e({}, disc) {
        e.init_rpc();
        n = e.bind(0x80000595u);
        e.on_end = [this](u32 what) {
            if (what != kRdData) return;
            const u32 head = e.r32(kRdData), tail = e.r32(kRdData + 4);
            if (head) e.write(e.r32(kRdData + 8), e.read(kRdData + 16, head));
            if (tail) e.write(e.r32(kRdData + 12), e.read(kRdData + 80, tail));
            ++ends;
        };
    }
    void read(u32 lsn, u32 sectors, u32 to) {
        e.write(kNcmdSend, words({lsn, sectors, to, 0, kRdData, kReadPos}));
        e.call(n, 1, 1, kNcmdSend, 24, 0, 0, kReadIntr, kRdData);
    }
    // To the end of a read; gives the longest the machine stood still in a step.
    double wait(u64 step, int& steps) {
        double longest = 0;
        for (const int before = ends; ends == before; ++steps) {
            const auto t = Clock::now();
            e.bus.advance(step);
            e.sif.service();
            e.pump();
            longest = std::max(longest, ms_since(t));
            REQUIRE(steps < 100'000'000);
            std::this_thread::yield();  // tests/xenon's kernel has one processor, and changes threads only where one gives way
        }
        return longest;
    }
    bool right(u32 lsn, u32 sectors, u32 at) {
        const auto got = e.read(at, sectors * 2048);
        for (u32 i = 0; i < got.size(); ++i)
            if (got[i] != SlowDisc::byte(lsn + i / 2048, i % 2048)) return false;
        return true;
    }
};

} // namespace

TEST_CASE("a slow disc does not hold up a machine with nothing to spare") {
    auto slow = std::make_unique<SlowDisc>(100);
    SlowDisc& disc = *slow;
    const auto d = p3fes360::disc_async(std::move(slow), 1, [](u64) { return std::int64_t{0}; });
    Game g(d.get());
    int steps = 0;
    for (u32 k = 0; k < 4; ++k) {
        const u32 to = kBuffer + (k & 1 ? 16 : 0), lsn = 1000 * k + 7, sectors = 5 + k;
        g.read(lsn, sectors, to);
        const auto t = Clock::now();
        const double longest = g.wait(p3fes360::kDiscAgain, steps);
        CHECK(ms_since(t) > 80);
        CHECK(longest < 60);
        CHECK(g.right(lsn, sectors, to));
    }
    CHECK(g.ends == 4);
    CHECK(disc.reads == 4);
    CHECK(steps > 100);
    CHECK(p3fes360::disc_told().starts_with("4 reads, 0.1 MB in "));
    CHECK(p3fes360::disc_told().empty());
}

TEST_CASE("one with time to spare waits for the data, not longer") {
    const auto d = p3fes360::disc_async(std::make_unique<SlowDisc>(50), 1, [](u64) { return std::int64_t{10'000'000}; });
    Game g(d.get());
    int steps = 0;
    const auto t = Clock::now();
    g.read(77, 3, kBuffer);
    g.wait(p3fes360::kDiscAgain, steps);
    CHECK(steps == 1);
    CHECK(ms_since(t) < 5'000);
    CHECK(g.right(77, 3, kBuffer));
}

TEST_CASE("a restarted IOP lets the read before it end first") {
    const auto d = p3fes360::disc_async(std::make_unique<SlowDisc>(100), 1, [](u64) { return std::int64_t{0}; });
    const auto t = Clock::now();
    {
        Game g(d.get());
        g.read(5, 2, kBuffer);
        p3fes360::disc_settle();
        CHECK(ms_since(t) > 80);
        CHECK(p3fes360::disc_ready(0));
        int steps = 0;
        g.wait(1000, steps);  // the disc is asked again, by the machine itself
        CHECK(g.right(5, 2, kBuffer));
    }
}

TEST_CASE("files are looked up once") {
    auto slow = std::make_unique<SlowDisc>(0);
    SlowDisc& disc = *slow;
    const auto d = p3fes360::disc_async(std::move(slow), 1, nullptr);
    for (int i = 0; i < 3; ++i) {
        const auto a = d->find_file("\\DATA.CVM;1"), b = d->find_file("\\NONE;1");
        REQUIRE((a && b));
        CHECK((a.value() && a.value()->lsn == 123));
        CHECK(!b.value());
    }
    CHECK(disc.looked == 2);
}

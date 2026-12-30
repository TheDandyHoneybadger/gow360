// host/wording.h: the memory card's messages speak of the console's storage, and nothing around them changes.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "../host/wording.h"

#include <memory>
#include <string>
#include <vector>

using namespace p3fes;
namespace wording = p3fes360::wording;

namespace {
constexpr u32 kFrom = 0x6B3000, kTo = 0x6B4000;

std::unique_ptr<EEMemory> program() {
    auto m = std::make_unique<EEMemory>();
    std::memset(m->ram_ptr(kFrom, kTo - kFrom), 0xEE, kTo - kFrom);
    for (const auto& l : wording::kLines) std::memcpy(m->ram_ptr(l.at, 64), std::string(l.was).c_str(), l.was.size() + 1);
    for (const auto& w : wording::kWords) m->write<u32>(w.at, w.was);
    return m;
}
std::vector<u8> bytes(EEMemory& m) {
    const u8* p = m.ram_ptr(kFrom, kTo - kFrom);
    return {p, p + (kTo - kFrom)};
}
std::string text(EEMemory& m, u32 at) { return reinterpret_cast<const char*>(m.ram_ptr(at, 64)); }
} // namespace

TEST_CASE("the messages change, each in its own bytes") {
    auto m = program();
    const auto before = bytes(*m);
    REQUIRE(wording::apply(*m));
    const auto after = bytes(*m);
    CHECK(text(*m, 0x6B3860) == "Checking Xbox 360 Storage");
    CHECK(m->read<u32>(wording::lines_of(15)) == 1);
    for (const auto& l : wording::kLines) CHECK(text(*m, l.at) == l.now);
    for (const auto& w : wording::kWords) CHECK(m->read<u32>(w.at) == w.now);
    for (u32 k = 0; k < before.size(); ++k) {
        if (before[k] == after[k]) continue;
        const u32 at = kFrom + k;
        bool ours = false;
        for (const auto& l : wording::kLines) ours |= at >= l.at && at < l.at + l.was.size();
        for (const auto& w : wording::kWords) ours |= at >= w.at && at < w.at + 4;
        CHECK(ours);
    }
}

TEST_CASE("a program that differs anywhere is left as it is") {
    for (const u32 at : {0x6B33F0u, 0x6B3B6Fu, wording::lines_of(21)}) {
        auto m = program();
        m->write<u8>(at, 0x7F);
        const auto before = bytes(*m);
        CHECK(!wording::apply(*m));
        CHECK(bytes(*m) == before);
    }
}

// What VIF1 makes of the game's DMA chains when it reads them where they are in RAM, against the same chains handed to it
// a native quadword at a time: every command it passes on, to the byte, and what it counts.
#include "kernel_test_util.h"
#include "p3fes/gs/gif.h"
#include "p3fes/gs/gs_core.h"
#include "p3fes/gs/vif1.h"
#include "p3fes/vu1/vu1_interp.h"

#include <random>

using namespace kt;
using namespace p3fes::gs;

namespace {

// Each command as text, its words as VU1 or the GS gets them.
struct Said final : GsPipe {
    std::string out;
    std::vector<u32> room;
    std::size_t left = 0;
    void word(u32 v) { char s[12]; std::snprintf(s, sizeof s, " %x", static_cast<unsigned>(v)); out += s; }
    void words(const u32* w, std::size_t n) { for (std::size_t i = 0; i < n; ++i) word(w[i]); }
    u32* reserve(u32 n) { room.assign(n + 1, 0xDEADBEEF); left = n; return room.data(); }
    void args(const UnpackArgs& a) { out += "\nunpack"; for (const u32 v : {a.code, a.cycle, a.mode, a.mask, a.tops}) word(v); words(a.row, 4); words(a.col, 4); }
    void unpack(const UnpackArgs& a, const u32* w, std::size_t n) override { args(a); words(w, n); }
    void mpg(u32 at, const u32* w, std::size_t n, const void*) override { out += "\nmpg"; word(at); words(w, n); }
    u32* unpack_reserve(const UnpackArgs& a, u32 n) override { args(a); return reserve(n); }
    u32* mpg_reserve(u32 at, u32 n, const void*) override { out += "\nmpg"; word(at); return reserve(n); }
    void reserve_done() override { words(room.data(), left); }
    void vu_run(u32 op, u32 imm, u32 top, u32 itop, u32 code, u64) override { out += "\nrun"; for (const u32 v : {op, imm, top, itop, code}) word(v); }
    void vu_reset() override { out += "\nreset"; }
    void gs_tag(u32 path) override { out += "\ntag"; word(path); }
    void gs_reg(u32 path, u32 reg, u64 v) override { out += "\nreg"; for (const u32 x : {path, reg, static_cast<u32>(v), static_cast<u32>(v >> 32)}) word(x); }
    void quad(const u128& q) { for (unsigned i = 0; i < 4; ++i) word(q.u32[i]); }
    void gs_packed(u32 path, u32 desc, const u128& q) override { out += "\npacked"; word(path), word(desc), quad(q); }
    void gs_image(u32 path, std::span<const u128> q) override { out += "\nimage"; word(path); for (const u128& v : q) quad(v); }
    void p1_flush() override { out += "\nflush"; }
    void p1_clear() override {}
    u64 seq() const noexcept override { return 0; }
    void sync_vu(SyncWhy) override {}
    void drain(SyncWhy) override {}
    std::size_t p1_queued() override { return 0; }
    bool p1_last_tag(u64, u32*) override { return false; }
};

struct ByQuads final : DmaChannelHandler {
    Vif1& vif;
    explicit ByQuads(Vif1& v) : vif(v) {}
    std::size_t transfer(u128* data, std::size_t qwc, u64) override { return vif.transfer(std::span<const u128>(data, qwc)); }
};

struct Machine {
    Rig r;
    GsCore core;
    Gif gif{core};
    vu1::VU1Interpreter vu;
    Vif1 vif{gif, core, vu};
    Said said;
    Vif1DmaHandler bytes{vif, nullptr};
    ByQuads quads{vif};
    explicit Machine(bool by_bytes) {
        gif.set_pipe(&said);
        vif.set_pipe(&said);
        r.k->bus().set_dma_handler(1, by_bytes ? static_cast<DmaChannelHandler*>(&bytes) : &quads);
        r.k->bus().write32(0x1000E000u, 1u);
    }
    void send(u32 tadr, bool tte) {
        r.k->bus().write32(0x10009030u, tadr);
        r.k->bus().write32(0x10009020u, 0);
        r.k->bus().write32(0x10009000u, tte ? 0x145u : 0x105u);
    }
};

// Chains of the shapes the game's have, in 32-bit words of its memory.
struct Chain {
    std::mt19937 g;
    std::vector<u32> tags, data;
    static constexpr u32 kTags = 0x100000, kData = 0x200000;

    void unpack(std::vector<u32>& to, u32& code, u32& cycle) {
        static constexpr u32 kFormats[] = {12, 8, 4, 0, 14, 10, 6, 13, 9, 5, 15};
        const u32 format = kFormats[g() % 11], num = 1 + g() % 40, wl = 1 + g() % 3;
        cycle = 0x01000000 | wl << 8 | (wl + g() % 4);
        code = 0x60000000 | format << 24 | num << 16 | (g() & 0xC3FF) | (g() % 5 ? 0 : 0x10000000);
        for (u32 n = unpack_data_words(code, cycle & 0xFFFF); n--;) to.push_back(static_cast<u32>(g()));
        while (to.size() % 4) to.push_back(g() % 6 ? 0 : 0x05000000u | g() % 3);  // NOPs, or STMOD
    }
    void tag(u32 id, u32 qwc, u32 addr, u32 c0, u32 c1) { tags.insert(tags.end(), {qwc | id << 28, addr, c0, c1}); }
    explicit Chain(u32 seed, bool tte) : g(seed) {
        for (u32 k = 0; k < 60; ++k) {
            std::vector<u32> w;
            u32 code = 0, cycle = 0;
            const u32 what = g() % 8;
            if (what < 4 && tte) {  // the codes in the tag, the vertices elsewhere
                unpack(w, code, cycle);
                tag(3, static_cast<u32>(w.size() / 4), kData + static_cast<u32>(data.size() * 4), cycle, code);
                data.insert(data.end(), w.begin(), w.end());
                continue;
            }
            const auto rnd = [&](u32 n) { while (n--) w.push_back(static_cast<u32>(g())); };
            if (what == 4) w = {0x20000000}, rnd(1), w.push_back(0x30000000), rnd(4), w.push_back(0x31000000), rnd(4), w.resize(16);
            else if (what == 5) w = {0, 0, 0, 0x4A000000 | (g() & 0x7F) | 4 << 16}, rnd(8);
            else if (what == 6) w = {0x03000100, 0x02000080, 0, 0x50000002, 0x00008001, 0x10000000, 0xE, 0}, rnd(4);  // A+D
            else w = {0x04000000 | g() % 256, 0x17000000, 0x10000000, 0x14000000 | g() % 512};
            tag(1, static_cast<u32>(w.size() / 4), 0, 0, 0);
            tags.insert(tags.end(), w.begin(), w.end());
        }
        tag(7, 0, 0, 0, 0);
    }
    void put(EEMemory& mem) const {
        for (std::size_t i = 0; i < tags.size(); ++i) guest_copy(mem.main_ram() + kTags + i * 4, &tags[i], 4);
        for (std::size_t i = 0; i < data.size(); ++i) guest_copy(mem.main_ram() + kData + i * 4, &data[i], 4);
    }
};

} // namespace

TEST_CASE("VIF1 makes the same of a chain's bytes as of its quadwords") {
    for (u32 seed = 1; seed <= 60; ++seed) {
        CAPTURE(seed);
        const bool tte = seed % 4 != 0;
        const Chain chain(seed, tte);
        std::unique_ptr<Machine> m[2];
        for (int i = 0; i < 2; ++i) {
            m[i] = std::make_unique<Machine>(i == 0);
            chain.put(m[i]->r.mem);
            m[i]->send(Chain::kTags, tte);
        }
        REQUIRE(m[0]->said.out.size() > 1000);
        CHECK(m[0]->said.out == m[1]->said.out);
        const VifStats &a = m[0]->vif.stats(), &b = m[1]->vif.stats();
        for (int c = 0; c < 128; ++c) CHECK(a.codes[c] == b.codes[c]);
        CHECK(a.unpack_qwords == b.unpack_qwords);
        CHECK(a.direct_qwords == b.direct_qwords);
        CHECK(a.vu_runs == b.vu_runs);
        CHECK(a.traps == 0);
        CHECK(m[0]->r.k->bus().read32(0x10009030u) == m[1]->r.k->bus().read32(0x10009030u));
    }
}

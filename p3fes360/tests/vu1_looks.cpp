// The fast version of a compiled VU1 program looks at some results only through others they go into (find_covered in
// compat/vu1/generator.h). Runs the invented programs on numbers that often leave the range of floats and counts the
// looks that would have missed one.
#include "p3fes/vu1/vu1_aot.h"
#include "p3fes/vu1/vu1_interp.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <random>

using namespace p3fes;
using namespace p3fes::vu1;
namespace p3fes::vu1::aot {
u32 g_vu1_found, g_vu1_missed;
}

struct Nowhere : IGifSink {
    void kick(std::span<const u128>) override {}
};

int main() {
    std::mt19937 g(3);
    Nowhere sink;
    u32 programs = 0;
    u64 pairs = 0;
    for (u32 k = 0; k < aot_program_count(); ++k) {
        const AotProgram& p = aot_programs()[k];
        ++programs;
        for (int round = 0; round < 60; ++round) {
            auto vu = std::make_unique<VU1Interpreter>(&sink);
            vu->reset();
            vu->load_micro(0, {p.image, p.pairs * 8u});
            vu->set_mode(VU1Mode::Aot);
            VU1State& s = vu->state();
            const u32 odds = 1u << (round % 10);  // one number in so many is not one
            const auto number = [&] {
                const u32 e = g() % odds == 0 ? 0xF0u + g() % 16 : 0x70u + g() % 32;
                return (g() & 0x807FFFFFu) | e << 23;
            };
            for (u32 r = 1; r < 32; ++r)
                for (u32& lane : s.vf[r]) lane = number();
            for (u32& lane : s.acc) lane = number();
            for (u32 r = 1; r < 16; ++r) s.vi[r] = static_cast<u16>(g());
            for (u32 at = 0; at < 16384; at += 4) {
                const u32 v = number();
                for (u32 k = 0; k < 4; ++k) s.data[at + k] = static_cast<u8>(v >> (8 * k));
            }
            s.status |= 0xC0u;
            pairs += vu->mscal(0, 20000).steps;
        }
    }
    std::printf("%u programs, %llu pairs: %u found through another result, %u missed\n", programs, static_cast<unsigned long long>(pairs),
                aot::g_vu1_found, aot::g_vu1_missed);
    return aot::g_vu1_missed || aot::g_vu1_found < 100;
}

// Random loads and stores through the adapter, against a byte-by-byte little-endian model of RAM. The decomp's tests
// mostly write and read back through the same path, which a consistent byte-order mistake would survive.
#include "p3fes/ee_context.h"
#include "p3fes/ee_memory.h"
#include "p3fes_recomp_rt.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

namespace p3fes::rt {
Fn lookup_func(std::uint32_t) { return nullptr; }
} // namespace p3fes::rt

using namespace p3fes;

static void fail(const char* op, u32 at, unsigned long long got, unsigned long long want) {
    std::printf("FAIL %s at %08x: %016llx, expected %016llx\n", op, at, got, want);
    std::exit(1);
}

int main() {
    constexpr u32 kBase = 0x00200000, kSize = 4096;
    auto mem = std::make_unique<EEMemory>();
    auto ctx = std::make_unique<EEContext>();
    ctx->memory = mem.get();
    std::vector<u8> model(kSize);
    std::mt19937_64 rng(1);
    const auto model_read = [&](u32 off, unsigned n) {
        u64 v = 0;
        for (unsigned i = 0; i < n; ++i) v |= u64(model[off + i]) << (8 * i);
        return v;
    };
    const auto model_write = [&](u32 off, unsigned n, u64 v) {
        for (unsigned i = 0; i < n; ++i) model[off + i] = u8(v >> (8 * i));
    };

    const int ops = 1000000;
    for (int k = 0; k < ops; ++k) {
        const unsigned op = rng() % 18;
        const u32 any = rng() % (kSize - 16);
        const u32 off2 = any & ~1u, off4 = any & ~3u, off8 = any & ~7u, off16 = any & ~15u;
        const u64 a = rng(), b = rng();
        ctx->gpr[4].u64[0] = kBase;
        ctx->gpr[5].u64[0] = a;
        ctx->gpr[5].u64[1] = b;
        const auto got = [&] { return ctx->gpr[5].u64[0]; };
        const auto expect = [&](const char* n, u32 off, u64 want) { if (got() != want) fail(n, off, got(), want); };
        switch (op) {
        case 0: rt::sb(*ctx, 5, 4, any); model_write(any, 1, a); break;
        case 1: rt::sh(*ctx, 5, 4, off2); model_write(off2, 2, a); break;
        case 2: rt::sw(*ctx, 5, 4, off4); model_write(off4, 4, a); break;
        case 3: rt::sd(*ctx, 5, 4, off8); model_write(off8, 8, a); break;
        case 4: rt::sq(*ctx, 5, 4, off16); model_write(off16, 8, a); model_write(off16 + 8, 8, b); break;
        case 5: rt::lbu(*ctx, 5, 4, any); expect("lbu", any, model_read(any, 1)); break;
        case 6: rt::lh(*ctx, 5, 4, off2); expect("lh", off2, u64(s64(s16(model_read(off2, 2))))); break;
        case 7: rt::lw(*ctx, 5, 4, off4); expect("lw", off4, u64(s64(s32(model_read(off4, 4))))); break;
        case 8: rt::ld(*ctx, 5, 4, off8); expect("ld", off8, model_read(off8, 8)); break;
        case 9:
            rt::lq(*ctx, 5, 4, off16);
            expect("lq", off16, model_read(off16, 8));
            for (unsigned i = 0; i < 16; ++i)
                if (ctx->gpr[5].u8[i] != model[off16 + i]) fail("lq lane", off16 + i, ctx->gpr[5].u8[i], model[off16 + i]);
            break;
        case 10:  // the compiler's unaligned pairs
            rt::swr(*ctx, 5, 4, any); rt::swl(*ctx, 5, 4, any + 3); model_write(any, 4, a); break;
        case 11: rt::sdr(*ctx, 5, 4, any); rt::sdl(*ctx, 5, 4, any + 7); model_write(any, 8, a); break;
        case 12: rt::lwr(*ctx, 5, 4, any); rt::lwl(*ctx, 5, 4, any + 3);
            expect("lwl/lwr", any, u64(s64(s32(model_read(any, 4))))); break;
        case 13: rt::ldr(*ctx, 5, 4, any); rt::ldl(*ctx, 5, 4, any + 7); expect("ldl/ldr", any, model_read(any, 8)); break;
        case 14: ctx->fpr[3] = u32(a); rt::swc1(*ctx, 3, 4, off4); model_write(off4, 4, u32(a)); break;
        case 15: rt::lwc1(*ctx, 3, 4, off4);
            if (ctx->fpr[3] != model_read(off4, 4)) fail("lwc1", off4, ctx->fpr[3], model_read(off4, 4)); break;
        case 16:
            for (unsigned i = 0; i < 4; ++i) { ctx->vu0.vf[7][i] = u32(rng()); model_write(off16 + 4 * i, 4, ctx->vu0.vf[7][i]); }
            rt::sqc2(*ctx, 7, 4, off16); break;
        case 17:
            rt::lqc2(*ctx, 7, 4, off16);
            for (unsigned i = 0; i < 4; ++i)
                if (ctx->vu0.vf[7][i] != model_read(off16 + 4 * i, 4)) fail("lqc2", off16 + 4 * i, ctx->vu0.vf[7][i], model_read(off16 + 4 * i, 4));
            break;
        }
    }
    for (u32 i = 0; i < kSize; ++i)
        if (mem->main_ram()[kBase + i] != model[i]) fail("byte", i, mem->main_ram()[kBase + i], model[i]);
    std::printf("%d operations, RAM identical byte by byte\n", ops);
}

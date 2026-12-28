// The picture on the screen, a row at a time: what gs::compose (gs_output.cpp) gives, for the display set-ups the game
// uses. Anything else still goes to it.
#include "p3fes360/compose.h"

#include <algorithm>

namespace p3fes360 {

using namespace p3fes;
using namespace p3fes::gs;

namespace {

struct Circuit {
    bool on = false;
    s32 x = 0, y = 0;
    u32 w = 0, h = 0, fbp = 0, fbw = 0, psm = 0, dbx = 0, dby = 0;
};

Circuit circuit(const DisplayRegs& r, unsigned c) {
    const u64 d = r.display[c], f = r.dispfb[c];
    const u32 across = bits(d, 23, 4) + 1, down = bits(d, 27, 2) + 1;
    Circuit k;
    k.on = (r.pmode >> c & 1) != 0;
    k.x = static_cast<s32>(bits(d, 0, 12) / across);
    k.y = static_cast<s32>(bits(d, 12, 11) / down);
    k.w = (bits(d, 32, 12) + 1) / across;
    k.h = (bits(d, 44, 11) + 1) / down;
    k.fbp = bits(f, 0, 9) * kBlocksPerPage;
    k.fbw = bits(f, 9, 6);
    k.psm = bits(f, 15, 5);
    k.dbx = bits(f, 32, 11);
    k.dby = bits(f, 43, 11);
    return k;
}

void read_row(const GsMemory& mem, const Circuit& k, u32 y, u32 w, u32* out) {
    y = (y + k.dby) & 2047;
    const u16* tbl = swizzle_tables().ct32[y & 31].data();
    const u32 base = k.fbp * kBlockBytes + (y >> 5) * k.fbw * kPageBytes;
    for (u32 i = 0; i < w; ++i) {
        const u32 x = (k.dbx + i) & 2047;
        out[i] = mem.read_u32(base + (x >> 6) * kPageBytes + tbl[x & 63]);
    }
}

} // namespace

bool compose_quick(const GsMemory& mem, const DisplayRegs& regs, Frame& out) {
    const Circuit a = circuit(regs, 0), b = circuit(regs, 1);
    const Circuit& top = a.on ? a : b;
    const bool two = a.on && b.on, by_field = (regs.smode2 & 3) == 3, fixed = (regs.pmode >> 5 & 1) != 0;
    if ((!a.on && !b.on) || top.psm > 1 || top.w == 0 || top.h == 0 || top.w > 2048 || top.h > 2048) return false;
    if (two && (b.psm > 1 || b.w != a.w || b.h != a.h || b.x != a.x || b.y != a.y || (regs.pmode >> 7 & 1))) return false;
    if (!a.on && (regs.pmode >> 7 & 1)) return false;  // the background instead of the second circuit
    if (a.on && !fixed) return false;  // blended by each pixel's own alpha
    const u32 w = top.w, h = top.h, alpha = a.on ? bits(regs.pmode, 8, 8) : 255;
    const u32 under = static_cast<u32>(regs.bgcolor & 0xFFFFFF);
    out.width = w;
    out.height = h;
    out.rgba.resize(std::size_t{w} * h);
    std::vector<u32> row1(w), row2(w, under);
    constexpr u32 M = 0x00FF00FF;
    for (u32 y = 0; y < h; ++y) {
        const u32 line = by_field ? y / 2 : y;
        u32* to = out.rgba.data() + std::size_t{y} * w;
        if (by_field && (y & 1)) {  // each line of the buffer twice
            std::copy(to - w, to, to);
            continue;
        }
        // The game's second circuit reads the line below or above the first's: it was read for the row before.
        if (two) {
            if (y && !by_field && a.fbp == b.fbp && a.fbw == b.fbw && a.dbx == b.dbx && b.dby + 1 == a.dby) row2.swap(row1);
            else read_row(mem, b, line, w, row2.data());
        }
        read_row(mem, top, line, w, row1.data());
        if (alpha == 255) {
            for (u32 x = 0; x < w; ++x) to[x] = row1[x] | 0xFF000000;
            continue;
        }
        const u32 rest = 255 - alpha;
        for (u32 x = 0; x < w; ++x) {
            // Two channels at once; (v + 1 + v / 256) / 256 is v / 255 for every v a channel can have here.
            const u32 p = row1[x], q = row2[x];
            const u32 rb = (p & M) * alpha + (q & M) * rest + 0x007F007F, g = (p >> 8 & 0xFF) * alpha + (q >> 8 & 0xFF) * rest + 0x7F;
            to[x] = ((rb + 0x00010001 + (rb >> 8 & M)) >> 8 & M) | ((g + 1 + (g >> 8)) & 0xFF00) | 0xFF000000;
        }
    }
    return true;
}

} // namespace p3fes360

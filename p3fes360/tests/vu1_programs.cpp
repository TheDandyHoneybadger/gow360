// Invents VU1 programs of every instruction the game's use, for tests/vu1's comparison of the compiled ones with the
// interpreter: vu1_programs DIR writes DIR/<address>.bin and DIR/census.json, as the decomp's generator reads them.
#include "p3fes/vu1/vu1_decode.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace p3fes;
using namespace p3fes::vu1;

// A program such as games write, by hand: vertices blended from four bones, lit by three lights, projected, clipped by a
// flag and stored as packets' registers are. Its loop is what the time of a model goes to; tests/vu1_bench.cpp runs it.
// Memory: 0-3 the projection, 4 scale, 5 offset, 6-8 light directions, 9-11 light colours, 12 ambient. A vertex is
// position, normal, texture, weights and the addresses of the four bones. VI10: input, VI2: output, VI3: end of input.
static std::vector<u32> skinning() {
    std::vector<u32> out;
    const u32 nop = kUpperNopWord, idle = kLowerNopWord, all = 15, xyz = 14;
    const auto pair = [&](u32 hi, u32 lo) { out.push_back(lo), out.push_back(hi); };
    const auto up = [](u32 op, u32 dest, u32 fd, u32 fs, u32 ft) { return dest << 21 | ft << 16 | fs << 11 | fd << 6 | op; };
    const auto mula = [&](u32 d, u32 fs, u32 ft, u32 bc) { return up(0x3C + bc, d, 6, fs, ft); };
    const auto madda = [&](u32 d, u32 fs, u32 ft, u32 bc) { return up(0x3C + bc, d, 2, fs, ft); };
    const auto madd = [&](u32 d, u32 fd, u32 fs, u32 ft, u32 bc) { return up(8 + bc, d, fd, fs, ft); };
    const auto lq = [](u32 ft, u32 is, int at) { return 15u << 21 | ft << 16 | is << 11 | (static_cast<u32>(at) & 0x7FFu); };
    const auto sq = [](u32 fs, u32 it, int at) { return 1u << 25 | 15u << 21 | it << 16 | fs << 11 | (static_cast<u32>(at) & 0x7FFu); };
    const auto ilw = [](u32 dest, u32 it, u32 is, u32 at) { return 4u << 25 | dest << 21 | it << 16 | is << 11 | at; };
    const auto iaddiu = [](u32 it, u32 is, u32 n) { return 8u << 25 | it << 16 | is << 11 | n; };
    const auto branch = [&](u32 op, u32 it, u32 is, u32 to) { return op << 25 | it << 16 | is << 11 | ((to - static_cast<u32>(out.size() / 2) - 1u) & 0x7FFu); };
    for (u32 k = 1; k <= 13; ++k) pair(nop, lq(k, 0, static_cast<int>(k) - 1));
    const u32 loop = static_cast<u32>(out.size() / 2), clip = loop + 80;
    pair(nop, lq(14, 10, 0));             // position
    pair(nop, lq(15, 10, 1));             // normal
    pair(nop, lq(16, 10, 2));             // texture
    pair(nop, lq(17, 10, 3));             // weights
    for (u32 k = 0; k < 4; ++k) pair(nop, ilw(8u >> k, 4 + k, 10, 4));
    for (u32 c = 0; c < 4; ++c) {        // the columns of the blended matrix: 22-25
        const u32 lower[4] = {lq(18, 4, static_cast<int>(c)), lq(19, 5, static_cast<int>(c)), lq(20, 6, static_cast<int>(c)), lq(21, 7, static_cast<int>(c))};
        const u32 upper[4] = {mula(all, 18, 17, 0), madda(all, 19, 17, 1), madda(all, 20, 17, 2), madd(all, 22 + c, 21, 17, 3)};
        if (c == 0) pair(nop, lower[0]);
        for (u32 k = 0; k < 4; ++k) pair(upper[k], k < 3 ? lower[k + 1] : c < 3 ? lq(18, 4, static_cast<int>(c) + 1) : idle);
    }
    pair(mula(all, 22, 14, 0), idle);    // the position in the world: 26
    pair(madda(all, 23, 14, 1), idle);
    pair(madda(all, 24, 14, 2), iaddiu(10, 10, 5));
    pair(madd(all, 26, 25, 0, 3), idle);
    pair(mula(xyz, 22, 15, 0), idle);    // the normal: 27
    pair(madda(xyz, 23, 15, 1), idle);
    pair(madd(xyz, 27, 24, 15, 2), idle);
    pair(mula(all, 1, 26, 0), idle);     // on the screen: 28
    pair(madda(all, 2, 26, 1), idle);
    pair(madda(all, 3, 26, 2), idle);
    pair(madd(all, 28, 4, 0, 3), idle);
    pair(mula(xyz, 7, 27, 0), idle);     // light: 29, then the colour: 30
    pair(madda(xyz, 8, 27, 1), 0x40u << 25 | 3u << 23 | 3u << 21 | 28u << 16 | 0u << 11 | 0x0Eu << 6 | 0x3C);  // DIV Q, VF00w, VF28w
    pair(madd(xyz, 29, 9, 27, 2), idle);
    pair(up(0x3F, xyz, 7, 28, 28), idle);                                                                    // CLIP
    pair(up(0x10, xyz, 29, 29, 0), idle);                                                                    // MAXx VF29, VF00x
    pair(mula(all, 10, 29, 0), idle);
    pair(madda(all, 11, 29, 1), idle);
    pair(madd(all, 30, 12, 29, 2), 0x40u << 25 | 0x0Eu << 6 | 0x3F);                                         // WAITQ
    pair(up(0x28, all, 30, 30, 13), 0x12u << 25 | 0x3FFFFu);                                                 // FCAND
    pair(up(0x1C, xyz, 28, 28, 0), idle);                                                                    // MULq
    pair(up(0x1C, xyz, 16, 16, 0), idle);
    pair(mula(xyz, 6, 0, 3), idle);
    pair(up(0x29, xyz, 28, 28, 5), idle);                                                                    // MADD
    pair(up(0x3C, all, 5, 30, 30), sq(16, 2, 0));                                                            // FTOI0
    pair(up(0x3D, all, 5, 28, 28), idle);                                                                    // FTOI4
    pair(nop, sq(30, 2, 1));
    pair(nop, branch(0x29, 1, 0, clip));                                                                     // IBNE
    pair(nop, sq(28, 2, 2));
    pair(nop, idle);
    // the end of the loop, to which the clipped vertices come back
    const u32 next = static_cast<u32>(out.size() / 2);
    pair(nop, branch(0x29, 3, 10, loop));
    pair(nop, iaddiu(2, 2, 3));
    pair(nop | kFlagE, idle);
    pair(nop, idle);
    while (out.size() / 2 < clip) pair(nop, idle);
    pair(nop, iaddiu(9, 0, 0x7FFF));
    pair(nop, branch(0x20, 0, 0, next));
    pair(nop, 5u << 25 | 1u << 21 | 9u << 16 | 2u << 11 | 2u);                                               // ISW.w
    return out;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string dir = argv[1];
    std::filesystem::create_directories(dir);
    std::mt19937 g(1);
    std::vector<u32> upper[static_cast<int>(UpperOp::Count)], lower[static_cast<int>(LowerOp::Count)];
    for (int k = 0; k < 60'000'000; ++k) {
        const u32 r = static_cast<u32>(g());
        const UpperOp u = decode_upper(r & 0x01FFFFFFu).op;
        if (in_census(u) && upper[static_cast<int>(u)].size() < 200) upper[static_cast<int>(u)].push_back(r & 0x01FFFFFFu);
        const u32 w = r & 1 ? (static_cast<u32>(g()) & 0x01FFFFFFu) | 0x80000000u : static_cast<u32>(g());
        const LowerOp l = decode_lower(w, false).op;
        if ((l == LowerOp::ILW || l == LowerOp::ILWR) && !decode_lower(w, false).dest) continue;  // loads nothing: no program has it
        if (in_census(l) && lower[static_cast<int>(l)].size() < 200) lower[static_cast<int>(l)].push_back(w);
    }
    upper[static_cast<int>(UpperOp::NOP)] = {kUpperNopWord};
    lower[static_cast<int>(LowerOp::NOP)] = {kLowerNopWord};
    std::vector<LowerOp> plain, branches;
    std::vector<UpperOp> uppers;
    for (int k = 0; k < static_cast<int>(LowerOp::Count); ++k) {
        const LowerOp op = static_cast<LowerOp>(k);
        if (!in_census(op) || op == LowerOp::LOI) continue;  // LOI is the I flag
        if (lower[k].empty()) return std::fprintf(stderr, "no encoding of lower op %d\n", k), 1;
        (is_branch(op) ? branches : plain).push_back(op);
    }
    for (int k = 0; k < static_cast<int>(UpperOp::Count); ++k) {
        if (!in_census(static_cast<UpperOp>(k))) continue;
        if (upper[k].empty()) return std::fprintf(stderr, "no encoding of upper op %d\n", k), 1;
        uppers.push_back(static_cast<UpperOp>(k));
    }
    const auto pick = [&](const auto& v) { return v[g() % v.size()]; };
    std::ofstream census(dir + "/census.json");
    for (int program = 10; program <= 34; ++program) {
        const u32 pairs = program == 34 ? 0 : 40 + g() % 260;
        std::vector<u32> words;
        if (program == 34) words = skinning();
        for (u32 k = 0; k < pairs; ++k) {
            u32 hi = pick(upper[static_cast<int>(pick(uppers))]), lo;
            const u32 kind = g() % 100;
            if (k + 2 == pairs || kind < 2) {  // the end, here or there
                hi |= kFlagE;
                lo = pick(lower[static_cast<int>(pick(plain))]);
            } else if (kind < 5) {
                hi |= kFlagI;
                lo = 0x3F800000u + (static_cast<u32>(g()) & 0x83FFFFFFu);
            } else if (kind < 14 && k + 2 < pairs) {
                const LowerOp op = pick(branches);
                lo = pick(lower[static_cast<int>(op)]);
                if (is_jump_register(op)) {  // to a pair set just before
                    if (k == 0) lo = kLowerNopWord;
                    else words[(k - 1) * 2] = (0x08u << 25) | (((lo >> 11) & 31u) << 16) | (g() % pairs), words[k * 2 - 1] &= ~kFlagI;
                } else {
                    lo = (lo & ~0x7FFu) | ((g() % pairs - k - 1u) & 0x7FFu);
                }
            } else {
                lo = pick(lower[static_cast<int>(pick(plain))]);
            }
            words.push_back(lo);
            words.push_back(hi);
        }
        char va[16];
        std::snprintf(va, sizeof va, "%08d", program);
        std::ofstream f(dir + "/" + va + ".bin", std::ios::binary);
        for (u32 w : words) f.write(reinterpret_cast<const char*>(&w), 4);
        census << "{\"name\": \"vu1_prog_" << program << "\", \"code_va\": \"0x" << va << "\"}\n";
    }
    return 0;
}

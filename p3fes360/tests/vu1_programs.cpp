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
    for (int program = 10; program <= 33; ++program) {
        const u32 pairs = 40 + g() % 260;
        std::vector<u32> words;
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

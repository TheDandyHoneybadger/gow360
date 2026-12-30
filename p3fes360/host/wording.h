// What the game says of its memory card, said of the console's storage: "Checking Xbox 360 Storage" when it starts.
// The messages are lines of ASCII in the program, and a table says which lines each message has and how many
// (sub_420A20 draws them, centred by that count). A new line takes the bytes of the one it replaces, so nothing moves;
// a message that needs fewer lines gets a lower count. All of it is checked first, and a program that differs is left alone.
#pragma once

#include "p3fes/ee_memory.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string_view>

namespace p3fes360::wording {

using p3fes::u32;
using p3fes::u8;

inline constexpr u32 kMessages = 0x6B3E00;  // 12 bytes each: its lines, how many, what is asked
inline constexpr u32 kBlank = 0x7CDA80;     // the table's own empty line

struct Line {
    u32 at;
    std::string_view was, now;
};
struct Word {
    u32 at, was, now;
};
constexpr u32 lines_of(u32 message) { return kMessages + 12 * message + 4; }

inline constexpr Line kLines[] = {
    {0x6B33F0, "No memory card (for PS2)", "No Xbox 360 Storage."},  // messages 0 and 16
    {0x6B3410, "inserted in MEMORY CARD slot 1.", "Your progress can't be saved."},
    {0x6B3440, "The memory card (for PS2) in", "Xbox 360 Storage is not"},  // 1
    {0x6B3460, "MEMORY CARD slot 1 is", "formatted. Format it?"},
    {0x6B34B0, "Formatting memory card (for PS2)", "Formatting Xbox 360 Storage"},  // 2
    {0x6B3500, "Do not remove memory card", "Do not turn off the game."},           // 2 and 7
    {0x6B3640, "memory card (for PS2) in", "Create a new save file?"},              // 5
    {0x6B3730, "Saving data on memory card", "Saving to Xbox 360 Storage"},         // 7
    {0x6B3860, "Checking memory card (8MB)", "Checking Xbox 360 Storage"},          // 15, as the game starts
    {0x6B3B20, "Insufficient free space on memory card", "Not enough free space"},  // 6 and 21
    {0x6B3B50, "(for PS2) in MEMORY CARD slot 1.", "in Xbox 360 Storage."},
};
inline constexpr Word kWords[] = {
    {0x6B3434, 0x6B3410, kBlank}, {lines_of(0), 3, 2},
    {0x6B34A8, 0x6B3480, kBlank}, {lines_of(1), 4, 3},
    {0x6B3574, 0x6B34E0, kBlank}, {0x6B357C, 0x6B3520, kBlank}, {lines_of(2), 7, 4},
    {0x6B3678, 0x6B3620, 0x6B3640}, {lines_of(5), 3, 1},
    {0x6B3710, 0x6B3690, 0x6B3B20}, {0x6B3714, 0x6B3640, 0x6B3B50}, {lines_of(6), 5, 2},
    {0x6B37C4, 0x6B3750, kBlank}, {0x6B37C8, 0x6B3770, 0x6B3500}, {lines_of(7), 8, 4},
    {lines_of(15), 2, 1},
    {0x6B3928, 0x6B38A0, 0x6B3900}, {lines_of(16), 6, 3},
    {0x6B3BC8, 0x6B3B80, kBlank}, {0x6B3BCC, 0x6B3BA8, 0x6B3900}, {lines_of(21), 7, 5},
};

/// False if the program doesn't have the messages where they are looked for; it is then as it was.
inline bool apply(p3fes::EEMemory& m) {
    for (const Line& l : kLines) {
        const u8* p = m.ram_ptr(l.at, static_cast<u32>(l.was.size()) + 1);
        if (!p || std::memcmp(p, l.was.data(), l.was.size()) != 0 || p[l.was.size()]) return false;
    }
    for (const Word& w : kWords)
        if (m.read<u32>(w.at) != w.was) return false;
    for (const Line& l : kLines) {
        u8* p = m.ram_ptr(l.at, static_cast<u32>(l.was.size()) + 1);
        std::memset(p, 0, l.was.size());
        std::memcpy(p, l.now.data(), l.now.size());
    }
    for (const Word& w : kWords) m.write<u32>(w.at, w.now);
    return true;
}
static_assert(std::all_of(std::begin(kLines), std::end(kLines), [](const Line& l) { return l.now.size() <= l.was.size(); }));

} // namespace p3fes360::wording

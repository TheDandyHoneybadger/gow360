// Under Xenia the first run of a block of a compiled VU1 program has it translated for the PC, which the game waited for
// at every change of scene; and so has that of a function of the game. A thread with nothing else to do has that done
// before (ahead.cpp).
#pragma once
#include "p3fes/ee_context.h"
#include "p3fes/vu1/vu1_aot.h"

#include <atomic>
#include <span>
#include <string>

// The game's functions that return at once when they are given no context, by cmake/ends.py; none but in the console's build.
namespace p3fes360 {
struct CallableAhead {
    void (*fn)(p3fes::EEContext*);
    p3fes::u32 size;  // in instructions
};
}
extern "C" {
extern const p3fes360::CallableAhead __start_p3fes_ahead[] __attribute__((weak));
extern const p3fes360::CallableAhead __stop_p3fes_ahead[] __attribute__((weak));
}

namespace p3fes360 {
inline std::span<const CallableAhead> callable_ahead() { return {__start_p3fes_ahead, __stop_p3fes_ahead}; }
using p3fes::u32;
inline std::atomic<const p3fes::vu1::AotProgram*> g_vu1_wanted{nullptr};  // the program VU1 has now
// A compiled program called with no step to take: it does nothing. In a function of its own, as it loses registers that
// this one saves and nothing here has a value in.
void nothing_of(const p3fes::vu1::AotProgram& p, p3fes::vu1::VU1State& s, p3fes::vu1::AotHost& host, u32 pc, p3fes::vu1::AotResult& r);
bool translate_ahead();                                                   // some of it; false: nothing is left to do
std::string translated_ahead();                                           // for the log
}

#pragma once
#include "p3fes/gs/gs_output.h"

namespace p3fes360 {

// gs::compose for a 32- or 24-bit buffer shown by one circuit, or by both in the same place, with a fixed blend; false
// for any other display. `out` keeps its memory from call to call.
bool compose_quick(const p3fes::gs::GsMemory& mem, const p3fes::gs::DisplayRegs& regs, p3fes::gs::Frame& out);

} // namespace p3fes360

#pragma once

#include "p3fes/ee_context.h"
#include "p3fes/ee_memory.h"

#include <bit>
#include <cstdint>

namespace p3fes360 {
// The width of a character's portrait in a conversation, in floating-point register `reg`, as it looks right on a
// picture wider than 4:3 (Machine::load_program's kAspect): narrower by as much as the picture is stretched.
inline void bust_up_width(p3fes::EEContext& ctx, unsigned reg) {
    const float shape = ctx.memory->read<float>(0x7CAD1Cu);
    if (shape > 1.4f && shape < 3.0f) ctx.fpr[reg] = std::bit_cast<std::uint32_t>(std::bit_cast<float>(ctx.fpr[reg]) * (4.0f / 3.0f) / shape);
}
} // namespace p3fes360

#pragma once

#include "p3fes/ee_context.h"

namespace p3fes360 {
// One turn of _rpSkinMatrixUpdating's loops, from the matrices at `bone` and `inverse` to `out`, and by the one in vf13 to
// vf16 if `to_world`: compat/skin.cpp. False, with nothing done, if the game's own instructions have to do it.
bool skin_step(p3fes::EEContext& ctx, std::uint32_t bone, std::uint32_t inverse, std::uint32_t out, bool to_world);
} // namespace p3fes360

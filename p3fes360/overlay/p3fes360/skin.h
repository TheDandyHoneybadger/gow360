#pragma once

#include "p3fes/ee_context.h"

namespace p3fes360 {
// One turn of _rpSkinMatrixUpdating's loops, from the matrices at `bone` and `inverse` to `out`, and by the one in vf13 to
// vf16 if `to_world`: compat/skin.cpp. False, with nothing done, if the game's own instructions have to do it.
bool skin_step(p3fes::EEContext& ctx, std::uint32_t bone, std::uint32_t inverse, std::uint32_t out, bool to_world);
// RwMatrixMultiply (sub_4C2F30): the matrix at `a` by the one at `b` into `dst`. False as above.
bool matrix_product(p3fes::EEContext& ctx, std::uint32_t dst, std::uint32_t a, std::uint32_t b);
// The keyframe `out` between those at `a` and `b` (sub_35A3F0), by the share of `b` in $f12, where their turns are so
// near that the game mixes them evenly: closer than the cosine at `limit`. False as above, and where they are not.
bool frame_mix(p3fes::EEContext& ctx, std::uint32_t out, std::uint32_t a, std::uint32_t b, std::uint32_t limit);
} // namespace p3fes360

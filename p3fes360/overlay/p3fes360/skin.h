#pragma once

#include "p3fes/ee_context.h"

namespace p3fes360 {
// What was done here and what was left to the game's own instructions, for the log.
struct SkinCounts {
    std::uint32_t bones, bones_left, keys, keys_left;
};
extern SkinCounts g_skin;
// One turn of _rpSkinMatrixUpdating's loops, from the matrices at `bone` and `inverse` to `out`, and by the one in vf13 to
// vf16 if `to_world`: compat/skin.cpp. False, with nothing done, if the game's own instructions have to do it.
bool skin_step(p3fes::EEContext& ctx, std::uint32_t bone, std::uint32_t inverse, std::uint32_t out, bool to_world);
// The same for as many turns as can be done at once, `out` going up to `end`, but for the last at the least: that one
// leaves the registers as they are to be. Returns how many.
std::uint32_t skin_bones(p3fes::EEContext& ctx, std::uint32_t bone, std::uint32_t inverse, std::uint32_t out, std::uint32_t end, bool to_world);
// RwMatrixMultiply (sub_4C2F30): the matrix at `a` by the one at `b` into `dst`. False as above.
bool matrix_product(p3fes::EEContext& ctx, std::uint32_t dst, std::uint32_t a, std::uint32_t b);
// The keyframe `out` between those at `a` and `b` (sub_35A3F0), by the share of `b` in $f12, where their turns are so
// near that the game mixes them evenly: closer than the cosine at `limit`. False as above, and where they are not.
bool frame_mix(p3fes::EEContext& ctx, std::uint32_t out, std::uint32_t a, std::uint32_t b, std::uint32_t limit);
// The keyframe schemes of RpHAnim, the packed one (sub_4F7560) and the plain (sub_464850): `count` frames `size` bytes
// apart from the two keys that each begins with, at the time in $f12. `custom` is the packed one's scale and place. Returns
// how many it did, up to one that is left to the game, and the cycles they took there.
std::uint32_t key_frames(p3fes::EEContext& ctx, std::uint32_t frame, std::uint32_t size, std::uint32_t count, std::uint32_t custom, bool packed, std::uint32_t& cycles);
// One frame between the keys at `a` and `b`, as the game calls for it: what the frame itself begins with may be another
// animation's keys still, when a new one is set. False as above.
bool key_frame(p3fes::EEContext& ctx, std::uint32_t frame, std::uint32_t a, std::uint32_t b, std::uint32_t custom, bool packed, std::uint32_t& cycles);
// The matrix of such a frame (sub_4F7470, sub_464760). False as above.
bool frame_matrix(p3fes::EEContext& ctx, std::uint32_t to, std::uint32_t frame);
// 64 bytes. False as above.
bool matrix_copy(p3fes::EEContext& ctx, std::uint32_t to, std::uint32_t from);
} // namespace p3fes360

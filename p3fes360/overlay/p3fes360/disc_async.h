// The disc read by a thread of its own, as the PS2's drive reads it: the game goes on, and hears of a read's end when the
// data are there (compat/disc_async.cpp).
#pragma once

#include "p3fes/hle/disc_source.h"

#include <functional>
#include <memory>
#include <span>
#include <string>

namespace p3fes360 {

// `disc` read by a thread on hardware thread `on`. `spare` says for how many microseconds the machine may stand still at
// a moment of its clock without falling behind the wall's; null: for as long as a read takes. One of these at a time.
std::unique_ptr<p3fes::hle::DiscSource> disc_async(std::unique_ptr<p3fes::hle::DiscSource> disc, unsigned on, std::function<std::int64_t(std::uint64_t)> spare);

// For the IOP's cdvdfsv, all from the machine's thread. A read has begun, which will be asked of the disc by the same
// three once disc_ready; without the above, or with none begun, that is at once.
void disc_begin(std::uint32_t lsn, std::uint32_t sectors, std::span<std::byte> to);
bool disc_ready(std::uint64_t now);
// Nothing is written there any more after this.
void disc_settle();
inline constexpr std::uint64_t kDiscAgain = 294'912 / 4;  // cycles until it is worth asking again

// What was read since the last call, for the log; empty: nothing.
std::string disc_told();

} // namespace p3fes360

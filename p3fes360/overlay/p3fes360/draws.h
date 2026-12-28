// Primitives of one draw state, gathered so that the state, the texture and its palette are prepared once and the
// rows can be shared out among threads. compat/draws.cpp; prepare.py puts it into the GS core.
#pragma once
#include <cstddef>
#include <functional>

namespace p3fes360 {

// Threads that draw besides the one that asks. Called while nothing is being drawn. On the console thread i of them
// runs on hardware[i].
void raster_helpers(unsigned count, const unsigned* hardware = nullptr);
unsigned raster_helpers();
// share(0..helpers) once each, share 0 on the caller; returns when all are done.
void raster_share(const std::function<void(unsigned)>& share);

// Primitives sent to `core` (none if null) are gathered while this lives.
template <class Core>
class GatherDraws {
public:
    explicit GatherDraws(Core* core) : core_(core) {
        if (core_) core_->gather_draws(true);
    }
    ~GatherDraws() {
        if (core_) core_->gather_draws(false);
    }
    GatherDraws(const GatherDraws&) = delete;
    GatherDraws& operator=(const GatherDraws&) = delete;

private:
    Core* core_;
};

} // namespace p3fes360

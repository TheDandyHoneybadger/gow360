#include "p3fes360/draws.h"

#include "pool.h"

namespace p3fes360 {
namespace {
Pool g_pool;
}

void raster_helpers(unsigned count, const unsigned* hardware) { g_pool.start(count, hardware); }
unsigned raster_helpers() { return g_pool.size(); }
void raster_share(const std::function<void(unsigned)>& share) { g_pool.share(share); }

} // namespace p3fes360

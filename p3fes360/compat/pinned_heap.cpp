// p3fes/pinned.h without fixed addresses: everything comes from the heap. What is lost is saving a machine state and
// resuming it in another process, a debugging aid of the PC port.
#include "p3fes/pinned.h"

namespace p3fes::pinned {
bool enable() { return false; }
bool enabled() { return false; }
void* alloc(std::size_t, std::size_t) { return nullptr; }
std::size_t arena_used() { return 0; }
bool owns(const void*) { return false; }
void* fiber_slot_lo(std::size_t) { return nullptr; }
void* fiber_slot_hi(std::size_t) { return nullptr; }
} // namespace p3fes::pinned

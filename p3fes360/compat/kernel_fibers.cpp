// The EE kernel's guest-thread stacks, over the fibers this repository already has (runtime/rt_fiber.c: PowerPC
// assembly on the console, host threads under Xenia, ucontext on a PC). FiberCtx::rsp holds the RtFiber.
//
// Left out: saving a machine state with its live stacks, a debugging aid of the PC port.
#include "kernel_core.h"
#include "p3fes/state_io.h"

extern "C" {
#include "rt_fiber.h"
}

namespace p3fes::hle {

using namespace kc;

Fiber* KernelHooks::create_fiber() {
    auto* f = new Fiber;
    f->ctx.rsp = rt_fiber_create(opts_.fiber_stack_bytes, &KernelHooks::fiber_entry, this);
    return f;
}

void KernelHooks::delete_fiber(Fiber* f) {
    if (!f || f == &host_fiber_) return;
    rt_fiber_delete(static_cast<RtFiber*>(f->ctx.rsp));
    delete f;
}

bool KernelHooks::state(StateIo& io) {
    io.fail("machine states are not supported on this host");
    return false;
}

} // namespace p3fes::hle

extern "C" void p3fes_fiber_switch(p3fes::hle::kc::FiberCtx* save, const p3fes::hle::kc::FiberCtx* load) {
    // Only the thread that entered the kernel has no fiber yet. One per thread is enough, whatever number of kernels.
    static thread_local RtFiber* host = nullptr;
    if (!save->rsp) {
        if (!host) host = rt_fiber_init_main();
        save->rsp = host;
    }
    rt_fiber_switch(static_cast<RtFiber*>(save->rsp), static_cast<RtFiber*>(load->rsp));
}

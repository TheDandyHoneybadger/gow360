#include "p3fes360/draws.h"

#include "p3fes360/place.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_ARCH_PPC)
#define P3FES360_PAUSE() __asm__ volatile("or 31,31,31" : : : "memory")
#else
#define P3FES360_PAUSE() __builtin_ia32_pause()
#endif

namespace p3fes360 {
namespace {

struct Pool {
    std::vector<std::thread> threads;
    std::mutex m;
    std::condition_variable work;
    std::atomic<unsigned> round{0}, left{0};
    std::atomic<bool> stop{false};
    const std::function<void(unsigned)>* share = nullptr;

    ~Pool() { end(); }
    void end() {
        {
            const std::lock_guard lock(m);
            stop = true;
        }
        work.notify_all();
        for (std::thread& t : threads) t.join();
        threads.clear();
        stop = false;
    }
    void helper(unsigned index, unsigned seen) {
        for (;;) {
            // Shares come close together while a picture is drawn; waking a sleeper costs more than this spin.
            for (int i = 0; i < 4000 && round.load(std::memory_order_acquire) == seen; ++i) P3FES360_PAUSE();
            if (round.load(std::memory_order_acquire) == seen) {
                std::unique_lock lock(m);
                work.wait(lock, [&] { return stop || round.load(std::memory_order_acquire) != seen; });
                if (stop) return;
            }
            seen = round.load(std::memory_order_acquire);
            (*share)(index);
            left.fetch_sub(1, std::memory_order_acq_rel);
        }
    }
} g_pool;

} // namespace

void raster_helpers(unsigned count, [[maybe_unused]] const unsigned* hardware) {
    g_pool.end();
    const unsigned now = g_pool.round;
    for (unsigned i = 0; i < count; ++i) {
        const int at = hardware ? static_cast<int>(hardware[i]) : -1;
        g_pool.threads.emplace_back([i, at, now] {
            if (at >= 0) place_worker(static_cast<unsigned>(at));
            g_pool.helper(i + 1, now);
        });
    }
}

unsigned raster_helpers() { return static_cast<unsigned>(g_pool.threads.size()); }

void raster_share(const std::function<void(unsigned)>& share) {
    if (g_pool.threads.empty()) return share(0);
    g_pool.share = &share;
    g_pool.left.store(raster_helpers(), std::memory_order_relaxed);
    {
        const std::lock_guard lock(g_pool.m);
        g_pool.round.fetch_add(1, std::memory_order_release);
    }
    g_pool.work.notify_all();
    share(0);
    for (unsigned i = 0; g_pool.left.load(std::memory_order_acquire); ++i) {
        if (i < 4000) P3FES360_PAUSE();
        else std::this_thread::yield();
    }
}

} // namespace p3fes360

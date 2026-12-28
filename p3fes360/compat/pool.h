// Threads that wait to share a piece of work with the one that brings it.
#pragma once

#include "p3fes360/place.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_ARCH_PPC)
#define P3FES360_PAUSE() __asm__ volatile("or 31,31,31" : : : "memory")
#else
#define P3FES360_PAUSE() __builtin_ia32_pause()
#endif

namespace p3fes360 {

class Pool {
public:
    ~Pool() { start(0); }
    // On the console thread i runs on hardware[i]. Called while nothing is being shared.
    void start(unsigned count, [[maybe_unused]] const unsigned* hardware = nullptr) {
        {
            const std::lock_guard lock(m_);
            stop_ = true;
        }
        work_.notify_all();
        for (std::thread& t : threads_) t.join();
        threads_.clear();
        stop_ = false;
        const unsigned now = round_;
        for (unsigned i = 0; i < count; ++i) {
            const int at = hardware ? static_cast<int>(hardware[i]) : -1;
            threads_.emplace_back([this, i, at, now] {
                if (at >= 0) place_worker(static_cast<unsigned>(at));
                help(i + 1, now);
            });
        }
    }
    unsigned size() const { return static_cast<unsigned>(threads_.size()); }
    // work(0..size()) once each, 0 on the caller; returns when all are done.
    void share(const std::function<void(unsigned)>& work) {
        if (threads_.empty()) return work(0);
        share_ = &work;
        left_.store(size(), std::memory_order_relaxed);
        {
            const std::lock_guard lock(m_);
            round_.fetch_add(1, std::memory_order_release);
        }
        work_.notify_all();
        work(0);
        for (unsigned i = 0; left_.load(std::memory_order_acquire); ++i) {
            if (i < 4000) P3FES360_PAUSE();
            else std::this_thread::yield();
        }
    }

private:
    void help(unsigned index, unsigned seen) {
        for (;;) {
            // Shares come close together; waking a sleeper costs more than this spin.
            for (int i = 0; i < 4000 && round_.load(std::memory_order_acquire) == seen; ++i) P3FES360_PAUSE();
            if (round_.load(std::memory_order_acquire) == seen) {
                std::unique_lock lock(m_);
                work_.wait(lock, [&] { return stop_ || round_.load(std::memory_order_acquire) != seen; });
                if (stop_) return;
            }
            seen = round_.load(std::memory_order_acquire);
            (*share_)(index);
            left_.fetch_sub(1, std::memory_order_acq_rel);
        }
    }

    std::vector<std::thread> threads_;
    std::mutex m_;
    std::condition_variable work_;
    std::atomic<unsigned> round_{0}, left_{0};
    std::atomic<bool> stop_{false};
    const std::function<void(unsigned)>* share_ = nullptr;
};

} // namespace p3fes360

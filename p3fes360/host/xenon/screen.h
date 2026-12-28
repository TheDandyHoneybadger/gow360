// The console's screen: the game's picture as a textured quad, and lines of text for what goes wrong. A thread of its
// own owns the GPU; the machine hands pictures over and never waits for the display.
#pragma once

#include "p3fes/gs/gs_types.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace p3fes360 {

class Screen {
public:
    // Opens the display and starts the thread; false, logged, when there is none.
    bool open(unsigned hardware_thread, bool wide);
    void close();
    // Any thread. The newest picture replaces one not shown yet.
    void show(const p3fes::gs::Frame& frame);
    // Any thread; an empty text takes it off.
    void say(const std::string& text);
    unsigned pictures_shown() const { return shown_.load(std::memory_order_relaxed); }
    unsigned pictures_dropped() const { return dropped_.load(std::memory_order_relaxed); }

private:
    struct Gpu;
    void run(unsigned hardware_thread);
    bool start(Gpu& g);
    bool present(Gpu& g);

    std::thread thread_;
    std::atomic<int> state_{0};  // 0 starting, 1 open, -1 failed
    std::atomic<bool> stop_{false}, wide_{false};
    std::atomic<unsigned> shown_{0}, dropped_{0};
    std::mutex m_;
    std::vector<std::uint32_t> waiting_;  // 0xFFRRGGBB
    std::uint32_t w_ = 0, h_ = 0;
    bool fresh_ = false;
    std::string text_;
};

} // namespace p3fes360

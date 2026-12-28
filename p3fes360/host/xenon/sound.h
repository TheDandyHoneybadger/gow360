// The console's sound: the machine's 48 kHz stereo mix into the kernel's render driver.
#pragma once

#include "p3fes/audio/audio_sink.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

namespace p3fes360 {

class Sound final : public p3fes::audio::AudioSink {
public:
    bool open(unsigned hardware_thread);
    void close();
    // The machine's thread. What does not fit is dropped: the machine never waits here.
    void push(p3fes::u64 first_frame, std::span<const p3fes::s16> interleaved) override;
    void report() const;

private:
    void feed(unsigned hardware_thread);
    std::uint32_t queued() const { return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire); }
    void put(const p3fes::s16* lr, std::uint32_t frames);  // null: silence

    static constexpr std::uint32_t kRing = 1u << 15;   // 683 ms
    static constexpr std::uint32_t kTarget = 48 * 60;  // 60 ms queued before sound starts, and again after running dry
    std::array<p3fes::s16, kRing * 2> ring_{};
    std::atomic<std::uint32_t> head_{0}, tail_{0};
    std::atomic<bool> stop_{false};
    p3fes::u64 next_ = 0;
    bool started_ = false;  // the machine's thread
    std::atomic<std::uint32_t> dry_{0}, dropped_{0};
    std::thread thread_;
    bool open_ = false;
};

} // namespace p3fes360

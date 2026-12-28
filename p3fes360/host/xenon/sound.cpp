#include "sound.h"

#include "xsdk/audio.h"
#include "xsdk/thread.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace p3fes360 {

using namespace p3fes;

bool Sound::open(unsigned hardware_thread) {
    if (const NTSTATUS st = xsdk_audio_open(0); !NT_SUCCESS(st)) {
        std::printf("[sound] xsdk_audio_open: 0x%08X\n", static_cast<unsigned>(st));
        return false;
    }
    open_ = true;
    thread_ = std::thread([this, hardware_thread] { feed(hardware_thread); });
    return true;
}

void Sound::close() {
    if (!open_) return;
    stop_ = true;
    xsdk_audio_close();  // wakes the feeder
    thread_.join();
    open_ = false;
}

void Sound::put(const s16* lr, std::uint32_t frames) {
    const std::uint32_t head = head_.load(std::memory_order_relaxed), space = kRing - queued();
    if (frames > space) {
        dropped_.fetch_add(frames - space, std::memory_order_relaxed);
        frames = space;
    }
    for (std::uint32_t i = 0; i < frames; ++i) {
        s16* d = &ring_[((head + i) & (kRing - 1)) * 2];
        d[0] = lr ? lr[i * 2] : s16{0};
        d[1] = lr ? lr[i * 2 + 1] : s16{0};
    }
    head_.store(head + frames, std::memory_order_release);
}

void Sound::push(u64 first, std::span<const s16> interleaved) {
    if (!open_) return;
    const auto frames = static_cast<std::uint32_t>(interleaved.size() / 2);
    if (started_ && first > next_) put(nullptr, static_cast<std::uint32_t>(std::min<u64>(first - next_, kTarget)));
    const u64 skip = started_ && first < next_ ? std::min<u64>(next_ - first, frames) : 0;
    put(interleaved.data() + skip * 2, frames - static_cast<std::uint32_t>(skip));
    next_ = std::max(next_, first + frames);
    started_ = true;
}

void Sound::feed(unsigned hardware_thread) {
    xsdk_thread_move(hardware_thread);
    bool playing = false;
    double pos = 0;  // between the ring's tail and the frame after it
    while (!stop_) {
        float* out = nullptr;
        const NTSTATUS st = xsdk_audio_next_frame(100, &out);
        if (st == STATUS_IO_TIMEOUT) continue;
        if (!NT_SUCCESS(st)) break;  // closed
        std::memset(out, 0, sizeof(float) * XSDK_AUDIO_FRAME_FLOATS);
        const std::uint32_t tail = tail_.load(std::memory_order_relaxed), have = queued();
        if (!playing && have >= kTarget) playing = true;
        if (playing) {
            // The machine's clock and the driver's part slowly: up to 0.5% faster or slower holds the queue in place.
            const double off = (static_cast<double>(have) - kTarget) / kTarget;
            const double step = 1.0 + std::clamp(0.01 * off, -0.005, 0.005);
            float* l = out + int{XSDK_AUDIO_FRONT_LEFT} * XSDK_AUDIO_FRAME_SAMPLES;
            float* r = out + int{XSDK_AUDIO_FRONT_RIGHT} * XSDK_AUDIO_FRAME_SAMPLES;
            for (int i = 0; i < XSDK_AUDIO_FRAME_SAMPLES; ++i) {
                const auto k = static_cast<std::uint32_t>(pos);
                if (k + 1 >= have) {  // ran dry: the rest is silence, till the queue has filled again
                    playing = false;
                    dry_.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
                const float t = static_cast<float>(pos - k);
                const s16* a = &ring_[((tail + k) & (kRing - 1)) * 2];
                const s16* b = &ring_[((tail + k + 1) & (kRing - 1)) * 2];
                l[i] = (static_cast<float>(a[0]) + static_cast<float>(b[0] - a[0]) * t) * (1.0f / 32768.0f);
                r[i] = (static_cast<float>(a[1]) + static_cast<float>(b[1] - a[1]) * t) * (1.0f / 32768.0f);
                pos += step;
            }
            const std::uint32_t used = std::min(static_cast<std::uint32_t>(pos), have);
            pos -= used;
            tail_.store(tail + used, std::memory_order_release);
        }
        xsdk_audio_queue_frame();
    }
}

void Sound::report() const {
    std::printf("[sound] ran dry %u times, %u frames dropped\n", static_cast<unsigned>(dry_.load()), static_cast<unsigned>(dropped_.load()));
}

} // namespace p3fes360

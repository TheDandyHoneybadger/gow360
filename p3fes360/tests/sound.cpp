// The console's sound path against a driver that only collects: a tone pushed in uneven pieces, some overlapping, must
// come out whole, in order and at its own level, the right channel in the right place; running dry must recover.
#include "sound.h"
#include "xsdk/audio.h"

#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <vector>

static std::mutex g_m;
static std::condition_variable g_cv;
static int g_wanted = 0;  // frames the driver asks for
static bool g_closed = false;
static float g_frame[XSDK_AUDIO_FRAME_FLOATS];
static std::vector<float> g_left, g_right;
static bool g_other = false;

NTSTATUS xsdk_audio_open(std::uint32_t) { return 0; }
NTSTATUS xsdk_audio_next_frame(std::uint32_t, float** f) {
    std::unique_lock lock(g_m);
    g_cv.wait(lock, [] { return g_wanted > 0 || g_closed; });
    if (g_closed) return static_cast<NTSTATUS>(0xC0000008u);
    *f = g_frame;
    return 0;
}
void xsdk_audio_queue_frame() {
    const std::lock_guard lock(g_m);
    g_left.insert(g_left.end(), g_frame, g_frame + 256);
    g_right.insert(g_right.end(), g_frame + 256, g_frame + 512);
    for (int i = 512; i < XSDK_AUDIO_FRAME_FLOATS; ++i) g_other |= g_frame[i] != 0;
    --g_wanted;
    g_cv.notify_all();
}
NTSTATUS xsdk_audio_close() {
    const std::lock_guard lock(g_m);
    g_closed = true;
    g_cv.notify_all();
    return 0;
}
static void play(int frames) {
    std::unique_lock lock(g_m);
    g_wanted = frames;
    g_cv.notify_all();
    g_cv.wait(lock, [] { return g_wanted == 0; });
}

int main() {
    static p3fes360::Sound sound;
    if (!sound.open(5)) return 1;
    // A ramp: each sample names its own place.
    std::vector<p3fes::s16> all;
    for (int i = 0; i < 48'000; ++i) {
        all.push_back(static_cast<p3fes::s16>(i % 20'000));
        all.push_back(static_cast<p3fes::s16>(-(i % 20'000)));
    }
    std::size_t at = 0;
    auto push = [&](std::size_t n, std::size_t again) {
        const std::size_t from = at - again;
        sound.push(from, {all.data() + from * 2, (n + again) * 2});
        at += n;
    };
    push(801, 0);
    play(4);  // less than the sound waits for: silence
    for (float v : g_left)
        if (v != 0) return std::printf("sound: played before its queue had filled\n"), 1;
    g_left.clear();
    g_right.clear();
    push(2'500, 17);
    for (int i = 0; i < 40; ++i) push(700 + i * 5, i % 3 * 50), play(3);

    int bad = 0;
    double prev = -1, longest = 0;
    for (std::size_t i = 0; i < g_left.size(); ++i) {
        const double v = g_left[i] * 32768.0;
        if (std::fabs(v + g_right[i] * 32768.0) > 0.01) ++bad;  // the channels are each other's mirror
        const double step = v - prev;
        if (i && v > 1 && prev < 19'990) longest = std::max(longest, std::fabs(step - 1.0));
        if (i && v > 1 && prev < 19'990 && std::fabs(step - 1.0) > 0.005 + 0.002) ++bad;  // nothing lost or repeated; 0.002: a float's last bit up here
        prev = v;
    }
    const std::size_t played = g_left.size();
    play(40);  // runs dry: silence, and a new start once the queue has filled
    const bool dry = g_left.back() == 0;
    push(4'000, 0);
    play(2);
    const bool back = g_left.back() != 0;
    sound.close();
    std::printf("sound: %zu samples, %d wrong, step off by at most %.4f; dry %d, back %d, other channels %s\n", played, bad, longest,
                dry, back, g_other ? "NOT silent" : "silent");
    return bad || !dry || !back || g_other || played < 20'000;
}

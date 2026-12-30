// Persona 3 FES on the Xbox 360, through xsdk. Everything is beside the .xex, in game:\ :
//   p3fes.iso, or its pieces p3fes.iso.000, p3fes.iso.001, ... (tools/split_iso.py): the user's own disc
//   p3fes.ps2   the memory card, made at the first start
//   p3fes.txt   optional, a setting a line: see Settings
//   p3fes.log   what happened
// Hold Back + Start + LB + RB for two seconds to leave.
//
// The console's six hardware threads: the game on 0, VU1 on 2, the GS rasteriser on 4, the screen on 3, sound on 5, what has VU1's
// programs translated ahead on 1.
#include "gpu/renderer.h"
#include "machine.h"
#include "p3fes/gs/gs_output.h"
#include "p3fes360/disc_async.h"
#include "p3fes/gs/gs_pipeline.h"
#include "p3fes360/compose.h"
#include "p3fes360/draws.h"
#include "screen.h"
#include "sound.h"
#include "xenos.h"

#include "xsdk/kernel.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"

#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

extern "C" {
#include "rt_fiber.h"
extern int rt_fiber_threads;

// newlib's clock() asks for it and xsdk has none: the time since the start, all of it as user time.
clock_t times(struct tms* t) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const clock_t c = static_cast<clock_t>(static_cast<long long>(ts.tv_sec) * CLOCKS_PER_SEC + ts.tv_nsec / (1000000000LL / CLOCKS_PER_SEC));
    if (t) *t = {c, 0, 0, 0};
    return c;
}
}

using namespace p3fes;

namespace {

struct Settings {
    std::string disc = "p3fes.iso", card = "p3fes.ps2";
    unsigned threads = 2;    // threads=0..2: GsPipelineOptions::threads
    unsigned raster = 3;     // raster=0..3: threads that help the GS draw
    bool gpu = true;         // gpu=0|1: draw by software, exactly and slowly, or on the GPU
    bool meshes = true;      // meshes=0|1: draw the common meshes without VU1
    bool smoke = false;      // smoke: run without a disc, till the program misses its data
    bool wide = true;        // wide=0|1: 16:9, the cameras seeing more to the sides; 0: the game's own 4:3
    unsigned scale = 2;      // scale=1|2: pixels each way the GPU draws the game's pictures with for one of the PS2's
    bool mute = false;       // mute
    bool unpaced = false;    // unpaced: as fast as it goes, to measure
    u64 vblanks = 0;         // vblanks=N: leave after N
    int fibers = -1;         // fibers=0|1: switch stacks, or a thread for each of the game's (Xenia); told apart if not given
};

Settings read_settings() {
    Settings s;
    std::FILE* f = std::fopen("p3fes.txt", "r");
    if (!f) return s;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        line[std::strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        char* eq = std::strchr(line, '=');
        const std::string key(line, eq ? static_cast<std::size_t>(eq - line) : std::strlen(line)), v = eq ? eq + 1 : "";
        const bool on = v != "0";
        if (key == "disc") s.disc = v;
        else if (key == "card") s.card = v;
        else if (key == "threads") s.threads = std::min(2u, static_cast<unsigned>(std::atoi(v.c_str())));
        else if (key == "raster") s.raster = std::min(3u, static_cast<unsigned>(std::atoi(v.c_str())));
        else if (key == "gpu") s.gpu = on;
        else if (key == "meshes") s.meshes = on;
        else if (key == "smoke") s.smoke = on;
        else if (key == "wide") s.wide = on;
        else if (key == "scale") s.scale = std::strtoul(v.c_str(), nullptr, 0) == 1 ? 1 : 2;
        else if (key == "mute") s.mute = on;
        else if (key == "unpaced") s.unpaced = on;
        else if (key == "vblanks") s.vblanks = std::strtoull(v.c_str(), nullptr, 0);
        else if (key == "fibers") s.fibers = on ? 1 : 0;
        else std::printf("[main] p3fes.txt: unknown setting '%s'\n", key.c_str());
    }
    std::fclose(f);
    return s;
}

u64 now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<u64>(ts.tv_sec) * 1'000'000u + static_cast<u64>(ts.tv_nsec) / 1000u;
}

// Xenia's game: takes no writes; the console's does. Nothing else tells the two apart as cheaply.
bool can_write_here() {
    std::FILE* f = std::fopen("p3fes.tmp", "wb");
    if (!f) return false;
    const bool ok = std::fputc(0, f) != EOF;
    const bool closed = std::fclose(f) == 0;
    std::remove("p3fes.tmp");
    return ok && closed;
}

u8 stick(int v, int other, bool up_is_low) {
    // A dead zone round the middle, then full travel a little before the rim, as the PC port has it.
    constexpr double kDead = 7849.0 / 32768.0, kFull = 0.9;
    const double x = v / 32768.0, y = other / 32768.0, m = std::sqrt(x * x + y * y);
    if (m <= kDead) return 0x80;
    const double reach = std::min((m - kDead) / (kFull - kDead), 1.0);
    const double square = std::max(std::fabs(x), std::fabs(y));  // the DUALSHOCK's axes reach its square's corners
    double a = x / square * reach;
    if (up_is_low) a = -a;
    return static_cast<u8>(std::clamp(std::floor((a < 0 ? 128.0 + a * 128.0 : 128.0 + a * 127.0) + 0.5), 0.0, 255.0));
}

// The first controller there is; false when there is none.
bool read_pad(hle::sif::PadInput& p, bool& leave) {
    namespace pb = hle::sif::pad_button;
    static constexpr struct { u16 from, to; } kMap[] = {
        {INPUT_GAMEPAD_A, pb::kCross},          {INPUT_GAMEPAD_B, pb::kCircle},     {INPUT_GAMEPAD_X, pb::kSquare},
        {INPUT_GAMEPAD_Y, pb::kTriangle},       {INPUT_GAMEPAD_START, pb::kStart},  {INPUT_GAMEPAD_BACK, pb::kSelect},
        {INPUT_GAMEPAD_DPAD_UP, pb::kUp},       {INPUT_GAMEPAD_DPAD_DOWN, pb::kDown},
        {INPUT_GAMEPAD_DPAD_LEFT, pb::kLeft},   {INPUT_GAMEPAD_DPAD_RIGHT, pb::kRight},
        {INPUT_GAMEPAD_LEFT_SHOULDER, pb::kL1}, {INPUT_GAMEPAD_RIGHT_SHOULDER, pb::kR1},
        {INPUT_GAMEPAD_LEFT_THUMB, pb::kL3},    {INPUT_GAMEPAD_RIGHT_THUMB, pb::kR3},
    };
    p = {};
    leave = false;
    static u32 last = 0;  // an empty port takes long to answer: the one that did last goes first
    for (u32 n = 0; n < 4; ++n) {
        const u32 port = (last + n) & 3;
        INPUT_STATE st;
        std::memset(&st, 0, sizeof st);
        if (XamInputGetState(port, 0, &st) != ERROR_SUCCESS) continue;
        last = port;
        const INPUT_GAMEPAD& g = st.gamepad;
        for (const auto& k : kMap)
            if (g.buttons & k.from) p.buttons = static_cast<u16>(p.buttons | k.to);
        if (g.left_trigger > 30) p.buttons = static_cast<u16>(p.buttons | pb::kL2);
        if (g.right_trigger > 30) p.buttons = static_cast<u16>(p.buttons | pb::kR2);
        p.lx = stick(g.thumb_lx, g.thumb_ly, false);
        p.ly = stick(g.thumb_ly, g.thumb_lx, true);
        p.rx = stick(g.thumb_rx, g.thumb_ry, false);
        p.ry = stick(g.thumb_ry, g.thumb_rx, true);
        constexpr u16 kLeave = INPUT_GAMEPAD_BACK | INPUT_GAMEPAD_START | INPUT_GAMEPAD_LEFT_SHOULDER | INPUT_GAMEPAD_RIGHT_SHOULDER;
        leave = (g.buttons & kLeave) == kLeave;
        return true;
    }
    return false;
}

// Text for the screen, broken to its width.
std::string wrap(const std::string& s) {
    std::string out;
    unsigned col = 0;
    for (char c : s) {
        if (col >= 110) {
            out += '\n';
            col = 0;
        }
        out += c;
        col = c == '\n' ? 0 : col + 1;
    }
    return out;
}

// What happens at every vertical blank of the game.
class Pacer {
public:
    Pacer(p3fes360::Machine& m, p3fes360::Screen& screen, const Settings& s) : m_(m), screen_(screen), s_(s) {}

    // The GPU draws what the GS does from here on, both on the GS's thread. Before the game runs.
    void draw_on(p3fes360::gpu::Renderer* renderer, p3fes360::Xenos* gpu, p3fes360::Meshes* meshes = nullptr) {
        renderer_ = renderer;
        meshes_ = meshes;
        gpu_ = gpu;
    }

    void tick() {
        const prof::Scope zone(prof::Zone::Present);  // of the breakdown: at the game's own speed, waiting for the next blank
        const u64 t0 = now_us();
        const auto& time = m_.kernel().bus().time();
        hle::sif::PadInput pad;
        bool leave = false;
        read_pad(pad, leave);
        m_.sif().iop().set_pad_input(0, pad);
        leave_since_ = leave ? (leave_since_ ? leave_since_ : t0) : 0;
        if ((leave_since_ && t0 - leave_since_ > 2'000'000) || (s_.vblanks && time.vblanks >= s_.vblanks)) m_.kernel().request_stop();
        picture(time.vblanks);
        stall(time.vblanks);
        if (!s_.unpaced) wait(time.cycles);
        waited_ += now_us() - t0;
        report(time.cycles, time.vblanks);
        before_ = m_.moment();
        before_at_ = now_us();
    }

    // How far the game's clock is ahead of the wall's there, in microseconds.
    std::int64_t spare(u64 cycles) const {
        return anchored_ ? static_cast<std::int64_t>(due(cycles) - now_us()) : 0;
    }

private:
    u64 due(u64 cycles) const { return wall0_ + (cycles - cycles0_) * 1000 / (kEeHz / 1000); }

    // Says of a blank that took a tenth of a second or more what the threads did meanwhile.
    void stall(u64 vblanks) {
        const u64 took = before_at_ ? now_us() - before_at_ : 0;
        if (took > 1'000'000 / 30) ++late_, longest_ = std::max(longest_, took);
        if (took < 100'000 || ++stalls_ > 10) return;
        std::printf("[stall] blank %llu: %llu ms; %s\n", static_cast<unsigned long long>(vblanks), static_cast<unsigned long long>(took / 1000), m_.since(before_).c_str());
    }

    // The picture shown, at every flip and at least every other blank, composed after the drawing queued before it.
    void picture(u64 vblanks) {
        gs::GsSystem& gs = m_.gs();
        if (gs.flip_count() == flips_ && ++since_ < 2) return;
        flips_ = gs.flip_count();
        since_ = 0;
        const gs::DisplayRegs regs = gs.priv().display();
        // The movies are 4:3 and stay so.
        if (const u64 now = m_.movie_pictures(); now != movie_) movie_ = now, movie_at_ = vblanks;
        const bool wide = s_.wide && (!movie_ || vblanks - movie_at_ > 20);
        auto compose = [this, &gs, regs, wide] {
            {
                const prof::Scope zone(prof::Zone::GsCrtc);
                if (renderer_) {
                    renderer_->present(regs, wide);
                    presented_.fetch_add(1, std::memory_order_relaxed);
                } else {
                if (!p3fes360::compose_quick(gs.core().mem(), regs, picture_)) picture_ = gs::compose(gs.core().mem(), regs);
                screen_.show(picture_);
                }
            }
            {
                const std::lock_guard lock(m_done_);
                ++done_;
            }
            composed_.notify_one();
        };
        ++asked_;
        gs::GsPipeline* pipe = gs.pipeline();
        if (!pipe) return compose();
        pipe->call_on_gs(compose);
        // No more than two pictures ahead of the drawing. The pipeline's own limit is a second of them, and once there it
        // holds the game still until half are drawn: the game ran and stood still by turns.
        const u64 t0 = now_us();
        {
            const prof::Scope zone(prof::Zone::GsWait);
            std::unique_lock lock(m_done_);
            composed_.wait(lock, [this] { return asked_ - done_ <= 2; });
        }
        drawing_ += now_us() - t0;
    }

    // Holds the game's clock to the wall's; one that has fallen behind by a tenth of a second runs on from there.
    void wait(u64 cycles) {
        const u64 wall = now_us(), due = this->due(cycles);
        if (!anchored_ || wall > due + 100'000) {
            anchored_ = true;
            wall0_ = wall;
            cycles0_ = cycles;
            return;
        }
        if (due > wall + 2'500) {  // a sleep takes up to a millisecond more
            const struct timespec ts = {0, static_cast<long>(due - wall - 2'000) * 1000L};
            nanosleep(&ts, nullptr);
        }
        while (now_us() < due) {
        }
    }

    void report(u64 cycles, u64 vblanks) {
        const u64 t = now_us();
        if (!said_) said_ = t, said_cycles_ = cycles, waited_ = drawing_ = 0;
        if (t - said_ < 5'000'000) return;
        const double secs = static_cast<double>(t - said_) / 1e6, game = static_cast<double>(cycles - said_cycles_) / kEeHz;
        std::printf("[main] blank %llu: %.1f%% of full speed, %.1f%% of the time at work, %.1f%% waiting for the drawing, %u pictures shown, %u dropped\n",
                    static_cast<unsigned long long>(vblanks), 100.0 * game / secs, 100.0 - static_cast<double>(waited_) / 1e4 / secs, static_cast<double>(drawing_) / 1e4 / secs,
                    screen_.pictures_shown() + presented_.load(std::memory_order_relaxed), screen_.pictures_dropped());
        if (late_) std::printf("[late] %u blanks took longer than a picture lasts (33 ms), the longest %llu ms\n", late_, static_cast<unsigned long long>(longest_ / 1000));
        std::printf("[time] %s\n", m_.where_time_went().c_str());
        if (const std::string top = m_.busiest(); !top.empty()) std::printf("[ee] called from: %s\n", top.c_str());
        if (const std::string top = m_.busiest_vu1(); !top.empty()) std::printf("[vu1] programs: %s\n", top.c_str());
        if (const std::string disc = p3fes360::disc_told(); !disc.empty()) std::printf("[disc] %s\n", disc.c_str());
        if (meshes_) std::printf("[mesh] %s\n", meshes_->report().c_str());
        if (renderer_) {
            // The CPU's threads and the GPU each by itself: the one nearest 100% is what holds the pictures back.
            std::string cpu;
            for (unsigned i = 0; i < m_.kThreads; ++i) cpu += (i ? ", " : "") + std::string(m_.kThreadNames[i]) + " " + std::to_string(m_.busy(i)) + "%";
            auto tell = [this, cpu] {
                std::printf("[gpu] %s; %s\n", renderer_->report().c_str(), gpu_->report().c_str());
                std::printf("[gpu time] %s\n", gpu_->time_told().c_str());
                std::printf("[profile] at work: CPU %s; GPU %u%%\n", cpu.c_str(), gpu_->busy());
            };
            if (gs::GsPipeline* pipe = m_.gs().pipeline()) pipe->call_on_gs(tell);
            else tell();
        }
        std::fflush(stdout);
        said_ = t;
        said_cycles_ = cycles;
        waited_ = drawing_ = 0;
        stalls_ = late_ = 0;
        longest_ = 0;
    }

    static constexpr u64 kEeHz = 294'912'000;
    p3fes360::Machine& m_;
    p3fes360::Screen& screen_;
    const Settings& s_;
    u64 flips_ = ~0ull, leave_since_ = 0, wall0_ = 0, cycles0_ = 0, waited_ = 0, said_ = 0, said_cycles_ = 0;
    unsigned since_ = 0;
    u64 movie_ = 0, movie_at_ = 0;  // the pictures of movies there were, and when the last came
    u64 drawing_ = 0;
    p3fes360::Machine::Moment before_;  // the last blank
    u64 before_at_ = 0;
    unsigned stalls_ = 0, late_ = 0;  // since the last report
    u64 longest_ = 0;
    std::mutex m_done_;
    std::condition_variable composed_;
    gs::Frame picture_;  // the GS's thread's
    p3fes360::gpu::Renderer* renderer_ = nullptr;
    p3fes360::Xenos* gpu_ = nullptr;
    p3fes360::Meshes* meshes_ = nullptr;
    std::atomic<unsigned> presented_{0};
    unsigned asked_ = 0, done_ = 0;  // pictures
    bool anchored_ = false;
};

// Leaves `why` on the screen until a button is pressed.
void explain(p3fes360::Screen& screen, const std::string& why) {
    std::printf("[main] %s\n", why.c_str());
    std::fflush(stdout);
    screen.say(wrap(why + "\n\nPress B to leave."));
    hle::sif::PadInput pad;
    for (bool leave = false; !(pad.buttons & hle::sif::pad_button::kCircle) && !leave;) {
        xsdk_thread_sleep(30);
        read_pad(pad, leave);
    }
}

} // namespace

int main() {
    xsdk_thread_move(0);
    std::printf("[main] Persona 3 FES, xsdk build of " __DATE__ "\n");
    Settings s = read_settings();
    const bool console = can_write_here();
    rt_fiber_threads = s.fibers >= 0 ? s.fibers : !console;
    if (!console && s.card.find(':') == std::string::npos) s.card = "cache:\\" + s.card;
    std::printf("[main] %s; card %s, %u graphics threads, drawing by %s\n", console ? "console" : "game: is read-only (Xenia?)", s.card.c_str(), s.threads,
                s.gpu ? "the GPU" : ("software and " + std::to_string(s.raster) + " more threads").c_str());

    static p3fes360::Screen screen;
    static p3fes360::Sound sound;
    if (!screen.open(3, s.wide)) return 1;
    screen.say("Persona 3 FES\n\nOpening the disc...");

    // Never destroyed: the game's threads are still suspended on their stacks when it stops.
    auto& m = *new p3fes360::Machine;
    auto& pacer = *new Pacer(m, screen, s);
    p3fes360::MachineOptions o;
    o.disc = s.disc;
    o.memcard = s.card;
    o.smoke = s.smoke;
    o.gs_threads = s.threads;
    if (s.wide) o.aspect = 16.0f / 9.0f;
    // Beside the GS's own thread (4): the sound's and the screen's, which mostly wait, then the one next to the game's.
    static constexpr unsigned kHelpers[] = {5, 3, 1};
    if (!s.gpu) o.raster_on.assign(kHelpers, kHelpers + s.raster);
    o.movies_on = {2, 4, 3, 5};  // during a movie VU1 and the GS have next to nothing to do
    static p3fes360::Xenos gpu;
    o.watch_on = 5;
    o.translate_on = 1;
    o.read_on = 1;
    if (!s.unpaced) o.spare = [&](u64 cycles) { return pacer.spare(cycles); };
    o.look = [] { gpu.look(); };
    o.log = [](const std::string& line) { std::printf("%s\n", line.c_str()); };
    o.on_vblank = [&] { pacer.tick(); };
    if (!s.mute && sound.open(5)) o.audio = &sound;
    if (const std::string why = m.init(std::move(o)); !why.empty()) {
        explain(screen, "The game cannot start.\n\n" + why + "\n\nPut your own disc beside this program as p3fes.iso.000, p3fes.iso.001, ...\n(tools/split_iso.py cuts it).");
        std::exit(1);
    }
    screen.say("");
    std::unique_ptr<p3fes360::gpu::Renderer> renderer;
    std::unique_ptr<p3fes360::Meshes> meshes;
    if (s.gpu) {
        if (screen.lend(p3fes360::gpu::kDisplayW, p3fes360::gpu::kDisplayH) && gpu.open()) {
            renderer = std::make_unique<p3fes360::gpu::Renderer>(m.gs().core(), gpu, [](const std::string& line) { std::printf("[gpu] %s\n", line.c_str()); }, false, 48u << 20, s.scale);
            if (s.meshes) {
                gs::GsPipeline* pipe = m.gs().pipeline();
                meshes = std::make_unique<p3fes360::Meshes>([&r = *renderer](const p3fes360::Mesh& mesh) { r.draw(mesh); },
                                                            [pipe](std::function<void()> f) { pipe ? pipe->emit_gs(std::move(f)) : f(); });
                m.gs().vif1().set_run_hook(meshes.get());
            }
            pacer.draw_on(renderer.get(), &gpu, meshes.get());
        } else {
            std::printf("[main] drawing by software: the GPU cannot be used\n");
            screen.take_back();
            p3fes360::raster_helpers(s.raster, kHelpers);
        }
    }
    const hle::RunResult r = m.run();
    if (renderer) {  // the GS's thread is gone
        pacer.draw_on(nullptr, nullptr);
        m.gs().vif1().set_run_hook(nullptr);
        renderer.reset();
        gpu.close();
        screen.take_back();
    }
    if (r.status != hle::RunStatus::Stopped) explain(screen, r.status == hle::RunStatus::Fatal ? "The game stopped: " + m.fatal() : "The game ended.");
    sound.report();
    sound.close();
    screen.close();
    std::printf("[main] leaving at blank %llu\n", static_cast<unsigned long long>(m.kernel().bus().time().vblanks));
    std::exit(0);
}

// The whole console the game sees, put together from the user's own copy: what the headless host (boot.cpp) and the
// Xbox 360 host (xenon_main.cpp) share.
#pragma once

#include "p3fes/audio/audio_sink.h"
#include "p3fes/ee_context.h"
#include "p3fes/ee_memory.h"
#include "p3fes/gs/gs_system.h"
#include "p3fes/hle/disc_source.h"
#include "p3fes/hle/kernel.h"
#include "native_movies.h"
#include "p3fes/hle/sif/sif.h"
#include "p3fes/ipu/ipu_system.h"
#include "p3fes/prof.h"
#include "p3fes360/skin.h"

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace p3fes360 {

using namespace p3fes;

struct MachineOptions {
    std::string disc;     // the image, whole or in pieces (host_file.cpp), or a folder with the disc's files
    std::string elf;      // SLUS_216.21; empty: the disc's
    std::string memcard;  // 8 MB image of the card in slot 1, made when missing; empty: no card
    bool smoke = false;   // neither: the program starts on empty RAM
    unsigned gs_threads = 0;  // GsPipelineOptions::threads
    std::vector<unsigned> raster_on;  // a thread that helps the GS draw for each: the console's hardware thread it runs on
    std::vector<unsigned> movies_on;  // the same for those that help to decode a movie
    int translate_on = -1;            // where one runs that has VU1's programs and the game translated before they are used (Xenia); -1: none
    int read_on = -1;                 // where a thread reads the disc while the game goes on; -1: the game waits for it
    std::function<std::int64_t(std::uint64_t)> spare;  // then: see disc_async.h
    int watch_on = -1;                // where a thread runs that looks at what the game does, for the log; -1: none
    std::function<void()> look;       // called at each of those looks; may be empty
    float aspect = 0;                 // of the picture the game's cameras are to fill; 0: its own 4:3
    audio::AudioSink* audio = nullptr;
    std::function<void(const std::string&)> log;  // may be empty
    // Every vertical blank, on the machine's thread and between two of its instructions.
    std::function<void()> on_vblank;
};

class Machine {
public:
    // Gives an empty string, or why the game cannot start.
    std::string init(MachineOptions o);
    // Until request_stop from on_vblank, the end of the program or an error, told by fatal().
    hle::RunResult run();
    const std::string& fatal() const { return fatal_; }
    // What each thread did since the last call, from the most to the least, in percent of its time. Needs watch_on.
    std::string where_time_went();
    static constexpr unsigned kThreads = 3;
    static constexpr const char* kThreadNames[kThreads] = {"game", "vu1", "gs"};
    unsigned busy(unsigned thread) const { return busy_[thread]; }  // percent of that time each worked, not waited
    // What each was found doing most between two moments, for a stall. Needs watch_on.
    struct Moment {
        u64 ticks[kThreads][prof::kZones] = {};
    };
    Moment moment() const;
    std::string since(const Moment& before) const;
    // The functions of the game running most since then, by the address each was called from. Needs watch_on.
    std::string busiest();
    std::string busiest_vu1();
    // How many pictures of movies were decoded so far.
    u64 movie_pictures() const { return movies_.stats().shown; }

    EEMemory& mem() { return *mem_; }
    EEContext& ctx() { return *ctx_; }
    gs::GsSystem& gs() { return *gs_; }
    hle::Kernel& kernel() { return *kernel_; }
    hle::sif::SifHle& sif() { return *sif_; }

private:
    std::string load_program();
    std::function<void(std::string_view)> log(const char* who);

    MachineOptions opt_;
    std::string fatal_;
    u32 entry_ = 0x00100008u;
    u64 vblanks_ = 0;
    u64 ticks_[kThreads][prof::kZones] = {};
    unsigned busy_[kThreads] = {};
    std::uint64_t vu1_runs_[3] = {}, vu1_slow_ = 0;  // aot_stats() and aot_slow_ops() as last reported
    u64 waited_[1 + static_cast<unsigned>(gs::SyncWhy::Count)] = {};  // the pipeline's waits, as last reported
    std::mutex watch_m_;
    std::condition_variable watch_cv_;
    std::unordered_map<u32, u32> seen_;  // how often the watching thread found each return address
    u32 looks_ = 0;
    std::unordered_map<u32, u32> seen_vu1_;  // and each VU1 program, by its address in the game's file
    std::string most_seen(std::unordered_map<u32, u32>& seen, u32& count);
    u32 looks_vu1_ = 0, undone_ = 0, careful_ = 0;
    SkinCounts skin_{};
    bool watching_ = false;
    std::unique_ptr<EEMemory> mem_;
    std::unique_ptr<EEContext> ctx_;
    std::unique_ptr<hle::Kernel> kernel_;
    std::unique_ptr<gs::GsSystem> gs_;
    std::unique_ptr<ipu::IpuSystem> ipu_;
    native::movies::NativeMovies movies_;
    std::unique_ptr<hle::DiscSource> disc_;
    std::unique_ptr<hle::sif::SifHle> sif_;
};

} // namespace p3fes360

#include "machine.h"
#include "wording.h"
#include "vu1/ahead.h"
#include "vu1/counts.h"

#include "p3fes/vu1/vu1_aot.h"

#include "elf_image.h"
#include "iso9660.h"
#include "p3fes/hle/memcard/iop_slot.h"
#include "p3fes/hle/memcard/source.h"
#include "p3fes/rt/rt_adapter.h"
#include "p3fes/rt_hooks.h"
#include "p3fes_recomp_rt.h"
#include "p3fes360/disc_async.h"
#include "p3fes360/draws.h"
#include "p3fes360/place.h"
#include "p3fes360/skin.h"

#include <utility>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <thread>
#include <vector>

namespace p3fes360 {

namespace {

constexpr const char* kProgram = "SLUS_216.21;1";
constexpr u32 kMaxProgramBytes = 32u << 20;

u32 le(const std::byte* p, int bytes) {
    u32 v = 0;
    for (int i = bytes; i-- > 0;) v = v << 8 | static_cast<u32>(p[i]);
    return v;
}

std::string message(const formats::Error& e) {
    return std::string(formats::error_name(e.code)) + " " + std::string(e.detail);
}

} // namespace

std::function<void(std::string_view)> Machine::log(const char* who) {
    return [this, who](std::string_view s) {
        if (opt_.log) opt_.log("[" + std::string(who) + "] " + std::string(s));
    };
}

std::string Machine::load_program() {
    std::vector<std::byte> file;
    if (!opt_.elf.empty()) {
        std::FILE* f = std::fopen(opt_.elf.c_str(), "rb");
        if (!f) return "cannot open " + opt_.elf;
        std::vector<std::byte> chunk(1u << 16);
        for (std::size_t n; (n = std::fread(chunk.data(), 1, chunk.size(), f)) > 0;) file.insert(file.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(n));
        std::fclose(f);
    } else {
        auto vol = hle::iso9660::read_volume(*disc_);
        if (!vol) return "disc: " + message(vol.error());
        auto rec = hle::iso9660::find(*disc_, vol.value(), kProgram);
        if (!rec) return "disc: " + message(rec.error());
        if (!rec.value()) return std::string("disc: no ") + kProgram;
        auto bytes = hle::iso9660::read_file(*disc_, *rec.value(), kMaxProgramBytes);
        if (!bytes) return "disc: " + message(bytes.error());
        file = std::move(bytes).value();
    }
    char sha[65];
    recomp::sha256_hex(reinterpret_cast<const std::uint8_t*>(file.data()), file.size(), sha);
    if (std::strcmp(sha, recomp::kSlusSha256) != 0) return std::string("the program is not the USA disc's SLUS_216.21 (sha256 ") + sha + ")";

    // That digest leaves one file, so its headers hold.
    const std::byte* p = file.data();
    entry_ = le(p + 24, 4);
    const u32 table = le(p + 28, 4), step = le(p + 42, 2), count = le(p + 44, 2);
    for (u32 i = 0; i < count; ++i) {
        const std::byte* h = p + table + i * step;
        if (le(h, 4) != 1) continue;  // PT_LOAD
        const u32 at = le(h + 4, 4), va = le(h + 8, 4), in_file = le(h + 16, 4), in_ram = le(h + 20, 4);
        if (!in_ram) continue;
        u8* dst = mem_->ram_ptr(va, in_ram);
        if (!dst || in_file > in_ram || at > file.size() || in_file > file.size() - at) return "a segment of the program does not fit";
        std::memset(dst, 0, in_ram);
        std::memcpy(dst, p + at, in_file);
    }
    // The game keeps its picture's shape in one number, which it makes every camera's view from (sub_1A4580 and
    // kwlnSetupMainCameraViewport in the decomp): a wider one sees more to the sides, and what is outside it is left out.
    constexpr u32 kAspect = 0x7CAD1C;
    if (const float was = mem_->read<float>(kAspect); opt_.aspect > 0) {
        if (was > 1.3f && was < 1.37f) mem_->write(kAspect, opt_.aspect);
        else log("main")("the picture stays 4:3: the program does not have its shape where it is looked for");
    }
    if (!wording::apply(*mem_)) log("main")("the memory card's messages stay the PlayStation's: they are not where they are looked for");
    return {};
}

std::string Machine::init(MachineOptions o) {
    opt_ = std::move(o);
    if (!opt_.smoke) {
        // A whole image or the first piece of one; folders go through the decomp's own way in.
        std::error_code ec;
        const bool folder = std::filesystem::is_directory(opt_.disc, ec);
        if (folder) {
            auto d = hle::open_user_disc(opt_.disc);
            if (!d) return opt_.disc + ": " + message(d.error());
            disc_ = std::move(d).value();
        } else {
            auto d = hle::IsoFileSource::open(opt_.disc);
            if (!d) return opt_.disc + ": " + message(d.error());
            disc_ = std::move(d).value();
        }
    }
    if (disc_ && opt_.read_on >= 0) disc_ = disc_async(std::move(disc_), static_cast<unsigned>(opt_.read_on), opt_.spare);
    mem_ = std::make_unique<EEMemory>();
    ctx_ = std::make_unique<EEContext>();
    ctx_->memory = mem_.get();
    if (!opt_.smoke)
        if (std::string why = load_program(); !why.empty()) return why;

    hle::KernelOptions ko;
    ko.fatal_sink = [this](const hle::FatalInfo& i) {
        char where[96];
        std::snprintf(where, sizeof where, " (pc %08x, ra %08x, thread %d)", static_cast<unsigned>(i.pc),
                      static_cast<unsigned>(ctx_->gpr[31].u64[0]), static_cast<int>(i.thread));
        fatal_ = i.message + where;
    };
    ko.log_sink = log("kernel");
    kernel_ = std::make_unique<hle::Kernel>(*mem_, *ctx_, std::move(ko));
    auto trap = [this](const std::string& what) { kernel_->hooks().fatal(*ctx_, ctx_->pc, what.c_str()); };

    gs_ = std::make_unique<gs::GsSystem>();
    gs_->attach(kernel_->bus());
    if (vu1::aot_program_count()) gs_->vu1().set_mode(vu1::VU1Mode::Aot);
    // A texture upload the VIF1 stream has just unmasked runs at once, before the draw that follows it.
    gs_->set_path3_ready_callback([this] { kernel_->retry_dma_now(2); });
    gs_->set_trap_handler([trap](const gs::VifTrap& t) { trap(std::string("VIF1/GS: ") + gs::to_string(t.kind)); });
    kernel_->set_vu_control_handler([this](u32 reg, u32 v) {
        if (reg == 28 && (v & 0x200u)) gs_->vu1_reset();
    });

    ipu_ = std::make_unique<ipu::IpuSystem>();
    ipu_->attach(kernel_->bus());
    ipu_->set_trap_handler([trap](const ipu::IpuTrap& t) { trap("IPU: " + t.message); });
    kernel_->add_device_service([this] { return ipu_->service(); });

    native::movies::g_service = &movies_;  // the game's player then never starts the IPU

    hle::sif::IopConfig ic;
    ic.log = log("iop");
    if (!opt_.memcard.empty()) {
        hle::memcard::OpenResult card = hle::memcard::open_or_create(opt_.memcard);
        if (card.ok) {
            auto slot = std::make_shared<hle::memcard::IopSlotConfig>();
            slot->slot1 = card.card;
            ic.memcard = slot;
            log("card")(card.description);
        } else {
            log("card")(card.error + ": the game runs without a memory card");
        }
    }
    sif_ = std::make_unique<hle::sif::SifHle>(*mem_, kernel_->bus(), ic, disc_.get());
    if (opt_.audio) sif_->iop().set_audio_output(opt_.audio);
    sif_->attach();
    hle::sif::install_sif_syscalls(*kernel_, *sif_);
    kernel_->add_device_service([this] {
        sif_->service();
        return sif_->next_event_cycles();
    });
    kernel_->add_device_service([this] {
        if (const u64 now = kernel_->bus().time().vblanks; now != vblanks_) {
            vblanks_ = now;
            if (opt_.on_vblank) opt_.on_vblank();
        }
        return ~0ull;
    });
    native::movies::movie_helpers(static_cast<unsigned>(opt_.movies_on.size()), opt_.movies_on.data());
    raster_helpers(static_cast<unsigned>(opt_.raster_on.size()), opt_.raster_on.data());
    if (opt_.gs_threads) {
        gs::GsPipelineOptions po;
        po.threads = opt_.gs_threads;
        // How much of a picture's work the game may hand over before it waits: 32 KB each. With 64 it stood still through
        // most of the drawing of a crowded room, and VU1 then idle while the game thought about the next picture. More than
        // two pictures ahead it does not get in any case (the pacer sees to that).
        po.max_batches = 384;
        // The game reads CSR at every blank, and would wait there till VU1 has done all it was given, in case a VU1
        // program signals: none of the game's does. (Should one, the pipeline goes back to waiting: prepare.py.)
        po.speculate_csr = true;
        gs_->start_pipeline(po);
        gs_->pipeline()->set_fail_handler([say = log("gs")](const char* what) { say(what); });
    }
    return {};
}

std::string Machine::where_time_went() {
    const prof::State* states[] = {&prof::g_prof, &prof::g_prof_threads[0], &prof::g_prof_threads[1]};
    std::string out;
    for (unsigned t = 0; t < kThreads; ++t) {
        busy_[t] = 0;
        u64 spent[prof::kZones], all = 0;
        for (unsigned z = 0; z < prof::kZones; ++z) {
            const u64 now = states[t]->ticks[z];
            spent[z] = now - ticks_[t][z];
            ticks_[t][z] = now;
            all += spent[z];
        }
        if (!all) continue;
        // A worker is in the host's zone between batches: waiting too.
        u64 idle = spent[static_cast<unsigned>(prof::Zone::GsWait)] + spent[static_cast<unsigned>(prof::Zone::Present)];
        if (t) idle += spent[static_cast<unsigned>(prof::Zone::Host)];
        busy_[t] = static_cast<unsigned>(((all - idle) * 100 + all / 2) / all);
        out += (out.empty() ? "" : "; ") + std::string(kThreadNames[t]) + " " + std::to_string(busy_[t]) + "% busy:";
        for (unsigned n = 0; n < 7; ++n) {  // the largest first
            const unsigned z = static_cast<unsigned>(std::max_element(spent, spent + prof::kZones) - spent);
            const unsigned percent = static_cast<unsigned>((spent[z] * 100 + all / 2) / all);
            if (!percent) break;
            out += " " + std::string(prof::zone_name(z)) + " " + std::to_string(percent) + "%";
            spent[z] = 0;
        }
    }
    const vu1::VU1AotStats& s = gs_->vu1().aot_stats();  // written by another thread: a number may be a moment old
    const u64 slow = vu1::aot_slow_ops();
    if (const u64 now[3] = {s.compiled_runs, s.interp_runs, s.bails}; now[0] + now[1] != vu1_runs_[0] + vu1_runs_[1]) {
        out += "; vu1 runs: " + std::to_string(now[0] - vu1_runs_[0]) + " compiled, " + std::to_string(now[1] - vu1_runs_[1]) +
               " interpreted, " + std::to_string(now[2] - vu1_runs_[2]) + " handed over, " + std::to_string(slow - vu1_slow_) + " operations out of range";
        vu1_slow_ = slow;
        std::copy(now, now + 3, vu1_runs_);
    }
    if (const gs::GsPipeline* pipe = gs_->pipeline()) {  // what the game waited for, in milliseconds
        const gs::GsPipelineStats& w = pipe->stats();
        const char* between = "; waited for ";
        const auto told = [&](const char* why, u64 ns, u64& before) {
            if (const u64 ms = (ns - before) / 1'000'000) out += std::exchange(between, ", ") + std::string(why) + " " + std::to_string(ms) + " ms";
            before = ns;
        };
        told("room in the queue", w.backpressure_ns, waited_[0]);
        for (unsigned k = 0; k < static_cast<unsigned>(gs::SyncWhy::Count); ++k) told(gs::to_string(static_cast<gs::SyncWhy>(k)), w.wait_ns[k], waited_[k + 1]);
    }
    return out;
}

Machine::Moment Machine::moment() const {
    const prof::State* states[] = {&prof::g_prof, &prof::g_prof_threads[0], &prof::g_prof_threads[1]};
    Moment m;
    for (unsigned t = 0; t < kThreads; ++t) std::copy(states[t]->ticks, states[t]->ticks + prof::kZones, m.ticks[t]);
    return m;
}
std::string Machine::since(const Moment& before) const {
    const Moment now = moment();
    std::string out;
    for (unsigned t = 0; t < kThreads; ++t) {
        u64 spent[prof::kZones], all = 0;
        for (unsigned z = 0; z < prof::kZones; ++z) all += spent[z] = now.ticks[t][z] - before.ticks[t][z];
        if (!all) continue;
        out += (out.empty() ? "" : "; ") + std::string(kThreadNames[t]);
        for (unsigned n = 0; n < 2; ++n) {
            const unsigned z = static_cast<unsigned>(std::max_element(spent, spent + prof::kZones) - spent);
            if (const u64 percent = (spent[z] * 100 + all / 2) / all; percent >= 5) out += " " + std::string(prof::zone_name(z)) + " " + std::to_string(percent) + "%";
            spent[z] = 0;
        }
    }
    char last[64];
    std::snprintf(last, sizeof last, "; vu1 last in %08x", static_cast<unsigned>(vu1::detail::g_aot_cur_va));
    return out + last;
}

std::string Machine::busiest() { return most_seen(seen_, looks_); }
std::string Machine::busiest_vu1() {
    std::string out = most_seen(seen_vu1_, looks_vu1_);
    if (out.empty()) return out;
    const u32 undone = ::p3fes360::g_vu1_undone, careful = ::p3fes360::g_vu1_careful;
    out += "; " + std::to_string(undone - undone_) + " blocks undone, " + std::to_string(careful - careful_) + " run carefully";
    undone_ = undone, careful_ = careful;
    const SkinCounts& c = g_skin;
    out += "; bones " + std::to_string(c.bones - skin_.bones) + " (" + std::to_string(c.bones_left - skin_.bones_left) + " the game's way), keyframes " +
           std::to_string(c.keys - skin_.keys) + " (" + std::to_string(c.keys_left - skin_.keys_left) + ")";
    skin_ = c;
    if (const std::string ahead = translated_ahead(); !ahead.empty()) out += "; " + ahead;
    return out;
}

std::string Machine::most_seen(std::unordered_map<u32, u32>& seen, u32& count) {
    std::vector<std::pair<u32, u32>> top;
    u32 looks;
    {
        const std::lock_guard lock(watch_m_);
        for (const auto& [at, n] : seen) top.emplace_back(n, at);
        looks = count;
        seen.clear();
        count = 0;
    }
    std::string out;
    std::sort(top.rbegin(), top.rend());
    if (top.size() > 12) top.resize(12);
    for (const auto& [n, at] : top) {
        char s[32];
        std::snprintf(s, sizeof s, "%s%08x %u%%", out.empty() ? "" : ", ", static_cast<unsigned>(at), static_cast<unsigned>((n * 100 + looks / 2) / looks));
        out += s;
    }
    return out;
}

hle::RunResult Machine::run() {
    // Where the time goes: the decomp's zones, by what the watching thread finds each thread in.
    for (prof::State* s : {&prof::g_prof, &prof::g_prof_threads[0], &prof::g_prof_threads[1]}) {
        s->on = true;
    }
    set_hooks(&kernel_->hooks());
    rt::bind_context(ctx_.get());
    kernel_->start(rt::lookup_func(entry_));
    std::thread watch;
    if (opt_.watch_on >= 0) {
        watching_ = true;
        watch = std::thread([this] {
            place_worker(static_cast<unsigned>(opt_.watch_on));
            std::unique_lock lock(watch_m_);
            while (watching_) {
                watch_cv_.wait_for(lock, std::chrono::milliseconds(2));
                if (opt_.look) opt_.look();
                for (prof::State* s : {&prof::g_prof, &prof::g_prof_threads[0], &prof::g_prof_threads[1]}) prof::look(*s);
                // Read while the game writes them: now and then a look is wrong.
                const u8 zone = static_cast<const volatile u8&>(prof::g_prof.cur);
                const u32 at = static_cast<u32>(static_cast<const volatile u64&>(ctx_->gpr[31].u64[0]));
                if (zone == static_cast<u8>(prof::Zone::Ee)) ++seen_[at], ++looks_;
                if (static_cast<const volatile u8&>(prof::g_prof_threads[0].cur) == static_cast<u8>(prof::Zone::Vu1))
                    ++seen_vu1_[u32{static_cast<const volatile u32&>(vu1::detail::g_aot_cur_va)}], ++looks_vu1_;
            }
        });
    }
    std::thread translate;
    std::atomic<bool> stop{false};
    if (opt_.translate_on >= 0)
        translate = std::thread([this, &stop] {
            place_worker(static_cast<unsigned>(opt_.translate_on));
            while (!stop.load(std::memory_order_relaxed))
                if (!translate_ahead()) std::this_thread::sleep_for(std::chrono::milliseconds(4));
        });
    const hle::RunResult r = kernel_->run_until(nullptr);
    stop = true;
    if (translate.joinable()) translate.join();
    if (watch.joinable()) {
        {
            const std::lock_guard lock(watch_m_);
            watching_ = false;
        }
        watch_cv_.notify_one();
        watch.join();
    }
    gs_->stop_pipeline();
    raster_helpers(0);
    native::movies::movie_helpers(0);
    if (opt_.audio) opt_.audio->flush();
    set_hooks(nullptr);
    return r;
}

} // namespace p3fes360

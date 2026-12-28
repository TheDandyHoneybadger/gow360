// Runs the game without video, sound or input, from the user's own copy, and leaves what it computed on disk:
//   p3boot --elf SLUS_216.21 --disc game.iso [--vblanks N] [--out DIR] [--trace FILE] [--quiet]
// DIR receives eeMemory.bin (32 MiB of RAM), gsMemory.bin (4 MiB of GS memory) and frame.png (the picture shown).
// FILE receives a line per vertical blank with hashes of both: the first line that differs between two hosts is where
// they part. With --smoke instead of --elf and --disc the program starts on empty RAM and without a disc: it gets no
// further than its missing data lets it, but both hosts must get equally far. Everything the game sees is a function of its own cycle count, so runs repeat exactly.
#include "elf_image.h"
#include "p3fes/ee_context.h"
#include "p3fes/ee_memory.h"
#include "p3fes/gs/gs_output.h"
#include "p3fes/gs/gs_system.h"
#include "p3fes/hle/disc_source.h"
#include "p3fes/hle/kernel.h"
#include "p3fes/hle/sif/sif.h"
#include "p3fes/ipu/ipu_system.h"
#include "p3fes/rt/rt_adapter.h"
#include "p3fes/rt_hooks.h"
#include "p3fes_recomp_rt.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>

using namespace p3fes;

namespace {

struct Options {
    std::string elf, disc, out = "p3boot-out", trace;
    u64 vblanks = 600;
    bool quiet = false, smoke = false;
};

[[noreturn]] void die(const std::string& what) {
    std::fprintf(stderr, "p3boot: %s\n", what.c_str());
    std::exit(1);
}

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--quiet") {
            o.quiet = true;
            continue;
        }
        if (a == "--smoke") {
            o.smoke = true;
            continue;
        }
        if (i + 1 >= argc) die("usage: p3boot --elf FILE --disc FILE [--vblanks N] [--out DIR] [--trace FILE] [--quiet]");
        const char* v = argv[++i];
        if (a == "--elf") o.elf = v;
        else if (a == "--disc") o.disc = v;
        else if (a == "--out") o.out = v;
        else if (a == "--trace") o.trace = v;
        else if (a == "--vblanks") o.vblanks = std::strtoull(v, nullptr, 0);
        else die("unknown option " + a);
    }
    if (!o.smoke && (o.elf.empty() || o.disc.empty())) die("--elf and --disc are needed: the files of your own copy of the game");
    return o;
}

u64 fnv(const u8* p, std::size_t n) {
    u64 h = 0xCBF29CE484222325ull;
    for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

void load_elf(const std::string& path, EEMemory& mem, u32& entry) {
    recomp::ElfImage elf;
    if (const auto r = elf.load(path.c_str()); r.error) die(path + ": " + r.error);
    entry = elf.entry();
    for (const auto& s : elf.segments()) {
        if (!s.memsz) continue;
        u8* dst = mem.ram_ptr(s.vaddr, s.memsz);
        const u8* src = elf.bytes_at(s.vaddr, s.filesz);
        if (!dst || (s.filesz && !src)) die(path + ": a segment does not fit main RAM");
        std::memset(dst, 0, s.memsz);
        if (s.filesz) std::memcpy(dst, src, s.filesz);
    }
}

void save(const std::filesystem::path& p, const u8* data, std::size_t n) {
    std::FILE* f = std::fopen(p.string().c_str(), "wb");
    const bool ok = f && std::fwrite(data, 1, n, f) == n;
    if (f) std::fclose(f);
    if (!ok) die("cannot write " + p.string());
}

} // namespace

int main(int argc, char** argv) {
    const Options opt = parse(argc, argv);
    std::filesystem::create_directories(opt.out);

    auto mem = std::make_unique<EEMemory>();
    auto ctx = std::make_unique<EEContext>();
    ctx->memory = mem.get();
    u32 entry = 0x00100008u;
    if (!opt.smoke) load_elf(opt.elf, *mem, entry);

    std::string fatal;
    auto log = [&](const char* who) {
        return [&, who](std::string_view s) {
            if (!opt.quiet) std::fprintf(stderr, "[%s] %.*s\n", who, static_cast<int>(s.size()), s.data());
        };
    };
    hle::KernelOptions ko;
    ko.fatal_sink = [&](const hle::FatalInfo& i) {
        char where[96];
        std::snprintf(where, sizeof where, " (pc %08x, ra %08x, thread %d)", i.pc, static_cast<u32>(ctx->gpr[31].u64[0]), i.thread);
        fatal = i.message + where;
    };
    ko.log_sink = log("kernel");
    auto kernel = std::make_unique<hle::Kernel>(*mem, *ctx, std::move(ko));
    auto trap = [&](const std::string& what) { kernel->hooks().fatal(*ctx, ctx->pc, what.c_str()); };

    auto gs = std::make_unique<gs::GsSystem>();
    gs->attach(kernel->bus());
    // A texture upload the VIF1 stream has just unmasked runs at once, before the draw that follows it.
    gs->set_path3_ready_callback([&] { kernel->retry_dma_now(2); });
    gs->set_trap_handler([&](const gs::VifTrap& t) { trap(std::string("VIF1/GS: ") + gs::to_string(t.kind)); });
    kernel->set_vu_control_handler([&](u32 reg, u32 v) {
        if (reg == 28 && (v & 0x200u)) gs->vu1_reset();
    });

    auto ipu = std::make_unique<ipu::IpuSystem>();
    ipu->attach(kernel->bus());
    ipu->set_trap_handler([&](const ipu::IpuTrap& t) { trap("IPU: " + t.message); });
    kernel->add_device_service([&] { return ipu->service(); });

    std::unique_ptr<hle::DiscSource> disc;
    if (!opt.smoke) {
        auto d = hle::open_user_disc(opt.disc);
        if (!d) die(opt.disc + ": " + std::string(formats::error_name(d.code())) + " " + d.detail());
        disc = std::move(d).value();
    }
    hle::sif::IopConfig ic;
    ic.log = log("iop");
    auto sif = std::make_unique<hle::sif::SifHle>(*mem, kernel->bus(), ic, disc.get());
    sif->attach();
    hle::sif::install_sif_syscalls(*kernel, *sif);
    kernel->add_device_service([&] {
        sif->service();
        return sif->next_event_cycles();
    });

    std::FILE* trace = opt.trace.empty() ? nullptr : std::fopen(opt.trace.c_str(), "w");
    if (!opt.trace.empty() && !trace) die("cannot write " + opt.trace);
    u64 seen = 0;
    kernel->add_device_service([&] {
        const auto& t = kernel->bus().time();
        if (t.vblanks != seen) {
            seen = t.vblanks;
            if (trace) {
                std::fprintf(trace, "%llu cycles=%llu flips=%llu ram=%016llx gs=%016llx\n", static_cast<unsigned long long>(seen),
                             static_cast<unsigned long long>(t.cycles), static_cast<unsigned long long>(gs->flip_count()),
                             static_cast<unsigned long long>(fnv(mem->main_ram(), EEMemory::kMainRamSize)),
                             static_cast<unsigned long long>(fnv(gs->core().mem().data(), gs::kVramBytes)));
                std::fflush(trace);
            }
            if (seen >= opt.vblanks) kernel->request_stop();
        }
        return ~0ull;
    });

    set_hooks(&kernel->hooks());
    rt::bind_context(ctx.get());
    kernel->start(rt::lookup_func(entry));
    const hle::RunResult r = kernel->run_until(nullptr);

    const std::filesystem::path out = opt.out;
    save(out / "eeMemory.bin", mem->main_ram(), EEMemory::kMainRamSize);
    save(out / "gsMemory.bin", gs->core().mem().data(), gs::kVramBytes);
    if (const gs::Frame frame = gs::compose(gs->core().mem(), gs->priv().display()); !frame.empty())
        gs::write_png((out / "frame.png").string(), frame);
    if (trace) std::fclose(trace);
    const char* how = r.status == hle::RunStatus::Stopped ? "stopped as asked" : r.status == hle::RunStatus::Fatal ? "FATAL" : "main thread ended";
    std::printf("p3boot: %s at vblank %llu, %llu flips, %llu cycles %s\n", how, static_cast<unsigned long long>(kernel->bus().time().vblanks),
                static_cast<unsigned long long>(gs->flip_count()), static_cast<unsigned long long>(ctx->cycles), fatal.c_str());
    set_hooks(nullptr);
    std::fflush(nullptr);
    std::_Exit(r.status == hle::RunStatus::Stopped ? 0 : 2);  // guest threads are still suspended on their stacks
}

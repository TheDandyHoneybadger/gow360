// Runs the game without video, sound or input, from the user's own copy, and leaves what it computed on disk:
//   p3boot --disc game.iso [--elf SLUS_216.21] [--card FILE] [--threads 0-2] [--raster 0-5] [--vblanks N] [--out DIR] [--trace FILE] [--gpu] [--quiet]
// Without --elf the program is the disc's own.
// DIR ("" for none) receives eeMemory.bin (32 MiB of RAM), gsMemory.bin (4 MiB of GS memory) and frame.png (the picture shown).
// --gpu: over the last blanks the console's GPU renderer draws too, on a model of the GPU, and leaves frame_gpu.png.
// Every 300 blanks it says where the time went. --raster: threads that help the GS draw.
// FILE receives a line per vertical blank with hashes of both: the first line that differs between two hosts is where
// they part. With --smoke instead of --disc the program starts on empty RAM and without a disc: it gets no
// further than its missing data lets it, but both hosts must get equally far. Everything the game sees is a function of its own cycle count, so runs repeat exactly.
#include "gpu/model.h"
#include "gpu/renderer.h"
#include "machine.h"
#include "p3fes/gs/gs_output.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>

using namespace p3fes;

namespace {

struct Options {
    std::string elf, disc, card, out = "p3boot-out", trace;
    u64 vblanks = 600;
    unsigned threads = 0, raster = 0;
    bool quiet = false, smoke = false, gpu = false;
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
        if (a == "--gpu") {
            o.gpu = true;
            continue;
        }
        if (i + 1 >= argc) die("usage: p3boot --disc FILE [--elf FILE] [--card FILE] [--threads 0-2] [--raster 0-5] [--vblanks N] [--out DIR] [--trace FILE] [--quiet]");
        const char* v = argv[++i];
        if (a == "--elf") o.elf = v;
        else if (a == "--disc") o.disc = v;
        else if (a == "--card") o.card = v;
        else if (a == "--threads") o.threads = static_cast<unsigned>(std::atoi(v));
        else if (a == "--raster") o.raster = static_cast<unsigned>(std::atoi(v));
        else if (a == "--out") o.out = v;
        else if (a == "--trace") o.trace = v;
        else if (a == "--vblanks") o.vblanks = std::strtoull(v, nullptr, 0);
        else die("unknown option " + a);
    }
    if (!o.smoke && o.disc.empty()) die("--disc is needed: the image of your own copy of the game");
    return o;
}

u64 fnv(const u8* p, std::size_t n) {
    u64 h = 0xCBF29CE484222325ull;
    for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

void save(const std::filesystem::path& p, const u8* data, std::size_t n) {
    std::FILE* f = std::fopen(p.string().c_str(), "wb");
    const bool ok = f && std::fwrite(data, 1, n, f) == n;
    if (f) std::fclose(f);
    if (!ok) die("cannot write " + p.string());
}

// The model's picture on the screen, 4:3 in the middle, against the software GS's stretched to it.
void compare(const p3fes360::gpu::Model& model, const gs::Frame& soft, const std::filesystem::path& out) {
    using p3fes360::gpu::kDisplayW, p3fes360::gpu::kDisplayH;
    if (model.shown.empty()) return;
    gs::Frame f;
    f.width = kDisplayW;
    f.height = kDisplayH;
    f.rgba = model.shown;
    for (u32& c : f.rgba) c |= 0xFF000000u;
    gs::write_png(out.string(), f);
    if (soft.empty()) return;
    const u32 across = kDisplayH * 4 / 3, left = (kDisplayW - across) / 2;
    u64 sum = 0, far = 0;
    for (u32 y = 0; y < kDisplayH; ++y)
        for (u32 x = 0; x < across; ++x) {
            const u32 a = f.at(left + x, y), b = soft.at(x * soft.width / across, y * soft.height / kDisplayH);
            int most = 0;
            for (int s = 0; s < 24; s += 8) {
                const int d = std::abs(static_cast<int>(a >> s & 255) - static_cast<int>(b >> s & 255));
                sum += static_cast<unsigned>(d);
                most = std::max(most, d);
            }
            far += most > 32;
        }
    std::printf("p3boot: the GPU's picture differs from the software's by %.2f of 255 on average; %.2f%% of it by more than 32\n",
                static_cast<double>(sum) / (3.0 * across * kDisplayH), 100.0 * static_cast<double>(far) / (across * kDisplayH));
}

} // namespace

int main(int argc, char** argv) {
    const Options opt = parse(argc, argv);
    if (!opt.out.empty()) std::filesystem::create_directories(opt.out);

    p3fes360::Machine m;
    std::unique_ptr<p3fes360::gpu::Model> model;
    std::unique_ptr<p3fes360::gpu::Renderer> renderer;
    constexpr u64 kModelBlanks = 60;
    std::FILE* trace = opt.trace.empty() ? nullptr : std::fopen(opt.trace.c_str(), "w");
    if (!opt.trace.empty() && !trace) die("cannot write " + opt.trace);

    p3fes360::MachineOptions mo;
    mo.disc = opt.disc;
    mo.elf = opt.elf;
    mo.memcard = opt.card;
    mo.smoke = opt.smoke;
    mo.gs_threads = opt.threads;
    mo.raster_on.resize(opt.raster);
    mo.movies_on.resize(2);
    if (!opt.quiet) mo.watch_on = 0;
    if (!opt.quiet) mo.log = [](const std::string& s) { std::fprintf(stderr, "%s\n", s.c_str()); };
    mo.on_vblank = [&] {
        const auto& t = m.kernel().bus().time();
        if (trace) {
            m.gs().quiesce();
            std::fprintf(trace, "%llu cycles=%llu flips=%llu ram=%016llx gs=%016llx\n", static_cast<unsigned long long>(t.vblanks),
                         static_cast<unsigned long long>(t.cycles), static_cast<unsigned long long>(m.gs().flip_count()),
                         static_cast<unsigned long long>(fnv(m.mem().main_ram(), EEMemory::kMainRamSize)),
                         static_cast<unsigned long long>(fnv(m.gs().core().mem().data(), gs::kVramBytes)));
            std::fflush(trace);
        }
        if (!opt.quiet && t.vblanks % 300 == 0) std::fprintf(stderr, "blank %llu: %s\n", static_cast<unsigned long long>(t.vblanks), m.where_time_went().c_str());
        if (opt.gpu && t.vblanks + kModelBlanks >= opt.vblanks) {
            m.gs().quiesce();
            if (!renderer) {
                model = std::make_unique<p3fes360::gpu::Model>();
                renderer = std::make_unique<p3fes360::gpu::Renderer>(m.gs().core(), *model, [](const std::string& s) { std::printf("p3boot: gpu: %s\n", s.c_str()); }, true);
            } else if (t.vblanks % 2 == 0 || t.vblanks >= opt.vblanks) {
                renderer->present(m.gs().priv().display(), false);
            }
        }
        if (t.vblanks >= opt.vblanks) m.kernel().request_stop();
    };
    if (const std::string why = m.init(std::move(mo)); !why.empty()) die(why);
    const hle::RunResult r = m.run();

    if (!opt.out.empty()) {
        const std::filesystem::path out = opt.out;
        save(out / "eeMemory.bin", m.mem().main_ram(), EEMemory::kMainRamSize);
        save(out / "gsMemory.bin", m.gs().core().mem().data(), gs::kVramBytes);
        if (const gs::Frame frame = gs::compose(m.gs().core().mem(), m.gs().priv().display()); !frame.empty() || model) {
            if (!frame.empty()) gs::write_png((out / "frame.png").string(), frame);
            if (model) compare(*model, frame, out / "frame_gpu.png");
        }
    }
    if (renderer) std::printf("p3boot: gpu: %s\n", renderer->report().c_str());
    if (trace) std::fclose(trace);
    const char* how = r.status == hle::RunStatus::Stopped ? "stopped as asked" : r.status == hle::RunStatus::Fatal ? "FATAL" : "main thread ended";
    std::printf("p3boot: %s at vblank %llu, %llu flips, %llu cycles, ram=%016llx gs=%016llx %s\n", how, static_cast<unsigned long long>(m.kernel().bus().time().vblanks),
                static_cast<unsigned long long>(m.gs().flip_count()), static_cast<unsigned long long>(m.ctx().cycles),
                static_cast<unsigned long long>(fnv(m.mem().main_ram(), EEMemory::kMainRamSize)),
                static_cast<unsigned long long>(fnv(m.gs().core().mem().data(), gs::kVramBytes)), m.fatal().c_str());
    std::fflush(nullptr);
    std::_Exit(r.status == hle::RunStatus::Stopped ? 0 : 2);  // guest threads are still suspended on their stacks
}

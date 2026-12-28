// The disc image whole and cut in pieces must read the same, across the cuts too.
#include "host_file.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace p3fes;

static void put(const std::string& path, const std::byte* p, std::size_t n) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f || std::fwrite(p, 1, n, f) != n) std::exit(2);
    std::fclose(f);
}

int main() {
    const std::string dir = "host_file_test.dir";
    std::filesystem::create_directories(dir);
    constexpr std::size_t kSize = 25'000, kPiece = 8'192;
    std::vector<std::byte> data(kSize);
    for (std::size_t i = 0; i < kSize; ++i) data[i] = static_cast<std::byte>(i * 2654435761u >> 13);
    put(dir + "/whole.iso", data.data(), kSize);
    for (std::size_t i = 0; i * kPiece < kSize; ++i)
        put(dir + "/cut.iso.00" + std::to_string(i), data.data() + i * kPiece, std::min(kPiece, kSize - i * kPiece));
    int bad = 0;
    for (const char* name : {"/whole.iso", "/cut.iso"}) {
        auto f = hle::HostFile::open(dir + name);
        if (!f || f.value()->size() != kSize) return std::printf("cannot open %s\n", name), 1;
        unsigned r = 1;
        for (int i = 0; i < 20'000; ++i) {
            r = r * 1103515245u + 12345u;
            const std::size_t at = (r >> 8) % kSize, n = (r >> 4) % (kSize - at) + 1;
            std::vector<std::byte> got(n);
            const auto res = f.value()->read_at(at, got);
            if (!res || std::memcmp(got.data(), data.data() + at, n) != 0) ++bad;
        }
        std::byte b;
        if (f.value()->read_at(kSize, {&b, 1})) ++bad;
    }
    std::filesystem::remove_all(dir);
    std::printf("host_file: %d wrong reads\n", bad);
    return bad != 0;
}

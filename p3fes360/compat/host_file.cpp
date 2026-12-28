// The disc image file over C stdio, which newlib has on the console. Reads are positioned by a seek under a lock.
//
// The image may also be cut in pieces, NAME.000, NAME.001, ..., all of one size but the last: the disc has 4.6 GB, a
// file on the console's drive at most 4, and an offset there 31 bits. tools/split_iso.py and `split -b 1G -d -a 3` cut it.
#include "host_file.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include <sys/types.h>

namespace p3fes::hle {

namespace {

std::mutex g_io;

struct Pieces {
    std::vector<std::FILE*> files;
    u64 piece = 0;  // bytes in every one but the last
    ~Pieces() {
        for (std::FILE* f : files) std::fclose(f);
    }
};

// Opens `path` and gives its size, or null.
std::FILE* open_sized(const std::filesystem::path& path, u64& size) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) return nullptr;
    std::FILE* f = std::fopen(path.string().c_str(), "rb");
    if (!f) return nullptr;
    const off_t end = fseeko(f, 0, SEEK_END) == 0 ? ftello(f) : off_t{-1};
    if (end < 0) {
        std::fclose(f);
        return nullptr;
    }
    size = static_cast<u64>(end);
    return f;
}

} // namespace

Result<std::unique_ptr<HostFile>> HostFile::open_with_share(const std::filesystem::path& path, unsigned long) {
    auto p = std::make_unique<Pieces>();
    u64 total = 0, size = 0;
    if (std::FILE* f = open_sized(path, size)) {
        p->files.push_back(f);
        p->piece = total = size;
    } else {
        for (unsigned i = 0; i < 1000; ++i) {
            char suffix[8];
            std::snprintf(suffix, sizeof suffix, ".%03u", i);
            std::FILE* f = open_sized(path.string() + suffix, size);
            if (!f) break;
            p->files.push_back(f);
            if (i == 0) p->piece = size;
            if (total != p->piece * i || size > p->piece) return Error{FormatError::Truncated, "the pieces of the file differ in size"};
            total += size;
        }
    }
    if (p->files.empty()) return Error{FormatError::Truncated, "cannot open host file"};
    return std::unique_ptr<HostFile>(new HostFile(p.release(), total));
}

Result<std::unique_ptr<HostFile>> HostFile::open(const std::filesystem::path& path) { return open_with_share(path, 0); }
Result<std::unique_ptr<HostFile>> HostFile::open_shared(const std::filesystem::path& path) { return open_with_share(path, 0); }

HostFile::~HostFile() { delete static_cast<Pieces*>(handle_); }

Result<std::size_t> HostFile::read_zero_fill(u64 offset, std::span<std::byte> dst) const {
    const auto& p = *static_cast<Pieces*>(handle_);
    std::size_t got = 0;
    const std::lock_guard lock(g_io);
    while (got < dst.size() && offset + got < size_) {
        const u64 at = offset + got;
        const auto k = static_cast<std::size_t>(at / p.piece);
        const u64 in = at % p.piece, left = std::min<u64>(p.piece, size_ - k * p.piece) - in;
        const auto want = static_cast<std::size_t>(std::min<u64>(left, dst.size() - got));
        std::FILE* f = p.files[k];
        std::clearerr(f);
        if (fseeko(f, static_cast<off_t>(in), SEEK_SET) != 0) return Error{FormatError::Truncated, "host file seek failed"};
        const std::size_t n = std::fread(dst.data() + got, 1, want, f);
        got += n;
        if (n < want) {
            if (std::ferror(f)) return Error{FormatError::Truncated, "host file read failed"};
            break;
        }
    }
    if (got < dst.size()) std::memset(dst.data() + got, 0, dst.size() - got);
    return got;
}

Result<std::size_t> HostFile::read_at(u64 offset, std::span<std::byte> dst) const {
    if (offset > size_ || dst.size() > size_ - offset)
        return Error{FormatError::Truncated, "host file ends before the requested range"};
    auto r = read_zero_fill(offset, dst);
    if (r && r.value() != dst.size()) return Error{FormatError::Truncated, "host file read was short"};
    return r;
}

} // namespace p3fes::hle

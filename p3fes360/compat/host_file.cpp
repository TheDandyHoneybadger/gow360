// The disc image file. Not over C stdio: newlib's fread asks for a buffer's worth at a time, 1 KB, whatever is wanted, and
// a level of the game took twenty thousand calls of the kernel. Reads bring their place along and need no lock.
//
// The image may also be cut in pieces, NAME.000, NAME.001, ..., all of one size but the last: the disc has 4.6 GB, a
// file on the console's drive at most 4, and an offset there 31 bits. tools/split_iso.py and `split -b 1G -d -a 3` cut it.
#include "host_file.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>

#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>

namespace p3fes::hle {

namespace {

constexpr std::size_t kMost = std::size_t{1} << 20;  // bytes asked for at once

struct Pieces {
    std::vector<int> files;
    u64 piece = 0;  // bytes in every one but the last
    ~Pieces() {
        for (int f : files) close(f);
    }
};

// Opens `path` and gives its size, or -1.
int open_sized(const std::filesystem::path& path, u64& size) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) return -1;
    const int f = open(path.string().c_str(), O_RDONLY);
    if (f < 0) return -1;
    const off_t end = lseek(f, 0, SEEK_END);
    if (end < 0) {
        close(f);
        return -1;
    }
    size = static_cast<u64>(end);
    return f;
}

} // namespace

Result<std::unique_ptr<HostFile>> HostFile::open_with_share(const std::filesystem::path& path, unsigned long) {
    auto p = std::make_unique<Pieces>();
    u64 total = 0, size = 0;
    if (const int f = open_sized(path, size); f >= 0) {
        p->files.push_back(f);
        p->piece = total = size;
    } else {
        for (unsigned i = 0; i < 1000; ++i) {
            char suffix[8];
            std::snprintf(suffix, sizeof suffix, ".%03u", i);
            const int f = open_sized(path.string() + suffix, size);
            if (f < 0) break;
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
    while (got < dst.size() && offset + got < size_) {
        const u64 at = offset + got;
        const auto k = static_cast<std::size_t>(at / p.piece);
        const u64 in = at % p.piece, left = std::min<u64>(p.piece, size_ - k * p.piece) - in;
        const auto want = static_cast<std::size_t>(std::min<u64>({left, dst.size() - got, kMost}));
        const ssize_t n = pread(p.files[k], dst.data() + got, want, static_cast<off_t>(in));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return Error{FormatError::Truncated, "host file read failed"};
        if (n == 0) break;
        got += static_cast<std::size_t>(n);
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

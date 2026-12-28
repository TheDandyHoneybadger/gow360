// The disc image file over C stdio, which newlib has on the console. Reads are positioned by a seek under a lock.
#include "host_file.h"

#include <cstdio>
#include <cstring>
#include <mutex>

#include <sys/types.h>

namespace p3fes::hle {

namespace {
std::mutex g_io;
}

Result<std::unique_ptr<HostFile>> HostFile::open_with_share(const std::filesystem::path& path, unsigned long) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) return Error{FormatError::Truncated, "not a file"};
    std::FILE* f = std::fopen(path.string().c_str(), "rb");
    if (!f) return Error{FormatError::Truncated, "cannot open host file"};
    off_t size = -1;
    if (fseeko(f, 0, SEEK_END) == 0) size = ftello(f);
    if (size < 0) {
        std::fclose(f);
        return Error{FormatError::Truncated, "cannot query host file size"};
    }
    return std::unique_ptr<HostFile>(new HostFile(f, static_cast<u64>(size)));
}

Result<std::unique_ptr<HostFile>> HostFile::open(const std::filesystem::path& path) { return open_with_share(path, 0); }
Result<std::unique_ptr<HostFile>> HostFile::open_shared(const std::filesystem::path& path) { return open_with_share(path, 0); }

HostFile::~HostFile() {
    if (handle_) std::fclose(static_cast<std::FILE*>(handle_));
}

Result<std::size_t> HostFile::read_zero_fill(u64 offset, std::span<std::byte> dst) const {
    auto* f = static_cast<std::FILE*>(handle_);
    std::size_t got = 0;
    {
        const std::lock_guard lock(g_io);
        std::clearerr(f);
        if (fseeko(f, static_cast<off_t>(offset), SEEK_SET) != 0) return Error{FormatError::Truncated, "host file seek failed"};
        got = std::fread(dst.data(), 1, dst.size(), f);
        if (got < dst.size() && std::ferror(f)) return Error{FormatError::Truncated, "host file read failed"};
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

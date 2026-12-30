#include "p3fes360/disc_async.h"

#include "p3fes/prof.h"
#include "p3fes360/place.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace p3fes360 {

using namespace p3fes;
using hle::DiscFile;
using hle::Result;

namespace {

u64 now_us() { return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }

class DiscAsync final : public hle::DiscSource {
public:
    DiscAsync(std::unique_ptr<hle::DiscSource> disc, unsigned on, std::function<s64(u64)> spare) : disc_(std::move(disc)), spare_(std::move(spare)) {
        reader_ = std::thread([this, on] { work(on); });
    }
    ~DiscAsync() override;

    Result<std::size_t> read_sectors(u32 lsn, u32 count, std::span<std::byte> to) override {
        {
            std::unique_lock lock(m_);
            if (job_ && job_->lsn == lsn && job_->sectors == count && job_->to.data() == to.data()) {
                done_.wait(lock, [this] { return job_->result.has_value(); });
                Result<std::size_t> r = std::move(*job_->result);
                job_.reset();
                return r;
            }
        }
        return disc_->read_sectors(lsn, count, to);
    }
    u32 sector_count() const override { return disc_->sector_count(); }
    const hle::DiscIdentity& identity() const override { return disc_->identity(); }
    // The game looks its few files up again and again, and each time takes a walk through the disc's folders.
    Result<std::optional<DiscFile>> find_file(std::string_view path) override {
        const std::string name(path);
        if (const auto known = files_.find(name); known != files_.end()) return known->second;
        auto r = disc_->find_file(path);
        if (r) files_.emplace(name, r.value());
        return r;
    }

    void begin(u32 lsn, u32 sectors, std::span<std::byte> to) {
        settle();
        {
            const std::lock_guard lock(m_);
            job_ = Job{lsn, sectors, to, std::nullopt, false};
        }
        asked_.notify_one();
    }
    bool ready(u64 now) {
        std::unique_lock lock(m_);
        const auto there = [this] { return !job_ || job_->result.has_value(); };
        if (there()) return true;
        const prof::Scope zone(prof::Zone::Present);  // the machine stands still only while it is ahead of the wall's clock
        if (!spare_) {
            done_.wait(lock, there);
            return true;
        }
        const s64 us = spare_(now);
        return us > 0 && done_.wait_for(lock, std::chrono::microseconds(us), there);
    }
    void settle() {
        std::unique_lock lock(m_);
        done_.wait(lock, [this] { return !job_ || job_->result.has_value(); });
        job_.reset();
    }
    std::string told() {
        const std::lock_guard lock(m_);
        if (!reads_) return {};
        char out[96];
        std::snprintf(out, sizeof out, "%u reads, %.1f MB in %u ms, the longest %u ms", static_cast<unsigned>(reads_), static_cast<double>(sectors_) / 512.0,
                      static_cast<unsigned>(us_ / 1000), static_cast<unsigned>(longest_ / 1000));
        reads_ = sectors_ = 0, us_ = longest_ = 0;
        return out;
    }

private:
    struct Job {
        u32 lsn, sectors;
        std::span<std::byte> to;
        std::optional<Result<std::size_t>> result;
        bool taken;
    };
    void work(unsigned on) {
        static prof::State own;  // or its zones would be the machine's thread's
        prof::t_prof = &own;
        place_worker(on);
        std::unique_lock lock(m_);
        for (;;) {
            asked_.wait(lock, [this] { return stop_ || (job_ && !job_->taken); });
            if (stop_) return;
            job_->taken = true;
            const u32 lsn = job_->lsn, sectors = job_->sectors;
            const std::span<std::byte> to = job_->to;
            lock.unlock();
            const u64 t0 = now_us();
            auto r = disc_->read_sectors(lsn, sectors, to);
            const u64 took = now_us() - t0;
            lock.lock();
            ++reads_, sectors_ += sectors, us_ += took, longest_ = std::max(longest_, took);
            job_->result.emplace(std::move(r));
            done_.notify_all();
        }
    }

    std::unique_ptr<hle::DiscSource> disc_;
    std::function<s64(u64)> spare_;
    std::map<std::string, std::optional<DiscFile>> files_;
    std::mutex m_;
    std::condition_variable asked_, done_;
    std::optional<Job> job_;
    bool stop_ = false;
    u32 reads_ = 0, sectors_ = 0;
    u64 us_ = 0, longest_ = 0;
    std::thread reader_;
};

DiscAsync* g_disc = nullptr;

DiscAsync::~DiscAsync() {
    {
        const std::lock_guard lock(m_);
        stop_ = true;
    }
    asked_.notify_one();
    reader_.join();
    if (g_disc == this) g_disc = nullptr;
}

} // namespace

std::unique_ptr<hle::DiscSource> disc_async(std::unique_ptr<hle::DiscSource> disc, unsigned on, std::function<s64(u64)> spare) {
    auto d = std::make_unique<DiscAsync>(std::move(disc), on, std::move(spare));
    g_disc = d.get();
    return d;
}
void disc_begin(u32 lsn, u32 sectors, std::span<std::byte> to) {
    if (g_disc) g_disc->begin(lsn, sectors, to);
}
bool disc_ready(u64 now) { return !g_disc || g_disc->ready(now); }
void disc_settle() {
    if (g_disc) g_disc->settle();
}
std::string disc_told() { return g_disc ? g_disc->told() : std::string(); }

} // namespace p3fes360

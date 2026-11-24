#include "fdl/io/IoQueue.hpp"

#include <fstream>

#include "fdl/platform/Thread.hpp"

namespace fdl {

namespace {

// Contiguous writes to one file are collected into blocks of this size as they're queued:
// one copy per byte, few allocations, few large writes.
constexpr std::size_t kBlock = std::size_t{1} << 20;       // the most one write job holds
constexpr std::size_t kFirstBlock = std::size_t{128} << 10;  // what a new job starts with
constexpr std::size_t kLookBack = 32;                         // jobs searched for one to continue
constexpr std::size_t kSpare = 4;                             // buffers kept for reuse

bool writeWholeFile(const std::filesystem::path& path, const std::string& data) {
    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f.write(data.data(), static_cast<std::streamsize>(data.size())) || !f.flush()) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    return !ec;
}

}  // namespace

IoQueue::IoQueue(std::function<void()> drained, std::size_t laneBytes, int threads)
    : laneBytes_(laneBytes), drained_(std::move(drained)) {
    for (int i = 0; i < std::max(1, threads); ++i) threads_.emplace_back([this] { run(); });
}

IoQueue::~IoQueue() {
    {
        std::lock_guard lk(m_);
        stop_ = true;
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
}

bool IoQueue::tryReserve(Lane lane, std::size_t len, bool force) {
    std::lock_guard lk(m_);
    LaneState& l = lanes_[lane];
    if (force || l.bytes == 0 || l.bytes + len <= laneBytes_) return true;  // an empty lane takes anything
    l.wasFull = true;
    return false;
}

bool IoQueue::write(Lane lane, const std::shared_ptr<File>& file, std::int64_t offset, const char* data, std::size_t len,
                    const std::shared_ptr<std::atomic<bool>>& failed, bool force) {
    {
        std::lock_guard lk(m_);
        LaneState& l = lanes_[lane];
        if (!force && l.bytes > 0 && l.bytes + len > laneBytes_) {
            l.wasFull = true;
            return false;
        }
        l.bytes += len;
        // Queued jobs are never in progress (threads take them off the queue first), so a
        // queued job can still grow: data continuing one needs no job of its own. With
        // several connections writing, the continuing job is not always the newest, so look
        // back a little, but never past a barrier (a job that is not a plain file write).
        std::size_t seen = 0;
        for (auto it = l.jobs.rbegin(); it != l.jobs.rend() && seen < kLookBack; ++it, ++seen) {
            Job& j = *it;
            if (!j.file) break;
            if (j.file == file && j.failed == failed && j.offset + static_cast<std::int64_t>(j.data.size()) == offset &&
                j.data.size() + len <= kBlock) {
                j.data.append(data, len);
                return true;
            }
        }
        Job j{file, {}, offset, takeBuffer(len), failed, {}};
        j.data.append(data, len);
        l.jobs.push_back(std::move(j));
        if (l.busy || l.jobs.size() > 1) return true;  // already queued or being worked on
        ready_.push_back(lane);
    }
    cv_.notify_one();
    return true;
}

bool IoQueue::write(Lane lane, const std::shared_ptr<File>& file, std::int64_t offset, std::string&& data,
                    const std::shared_ptr<std::atomic<bool>>& failed, bool force) {
    if (!tryReserve(lane, data.size(), force)) return false;
    push(lane, Job{file, {}, offset, std::move(data), failed, {}});
    return true;
}

void IoQueue::writeFile(Lane lane, const std::filesystem::path& path, std::string&& data,
                        const std::shared_ptr<std::atomic<bool>>& failed) {
    push(lane, Job{nullptr, path, 0, std::move(data), failed, {}});
}

void IoQueue::post(Lane lane, std::function<void()> job) { push(lane, Job{nullptr, {}, 0, {}, nullptr, std::move(job)}); }

bool IoQueue::hasRoom(Lane lane) const {
    std::lock_guard lk(m_);
    auto it = lanes_.find(lane);
    return it == lanes_.end() || it->second.bytes <= laneBytes_ / 2;
}

// A cleared buffer to fill: a recycled one when there is one (no allocation), else a new one.
std::string IoQueue::takeBuffer(std::size_t len) {
    std::string b;
    if (!spare_.empty()) {
        b = std::move(spare_.back());
        spare_.pop_back();
    }
    b.reserve(std::max(len, kFirstBlock));
    return b;
}

void IoQueue::push(Lane lane, Job&& j) {
    {
        std::lock_guard lk(m_);
        LaneState& l = lanes_[lane];
        l.bytes += j.data.size();
        l.jobs.push_back(std::move(j));
        if (l.busy || l.jobs.size() > 1) return;  // already queued or being worked on
        ready_.push_back(lane);
    }
    cv_.notify_one();
}

void IoQueue::run() {
    platform::setThreadName("fdl-disk");
    for (;;) {
        Lane lane = 0;
        Job j;
        {
            std::unique_lock lk(m_);
            cv_.wait(lk, [&] { return stop_ || !ready_.empty(); });
            if (ready_.empty()) return;  // stopping, all done
            lane = ready_.front();
            ready_.pop_front();
            LaneState& l = lanes_[lane];
            l.busy = true;
            j = std::move(l.jobs.front());
            l.jobs.pop_front();
        }
        bool skip = j.failed && *j.failed;
        if (!j.path.empty()) {
            if (!skip && !writeWholeFile(j.path, j.data) && j.failed) *j.failed = true;
        } else if (!j.file) {
            j.fn();
        } else if (!skip && !j.file->writeAt(j.offset, j.data.data(), j.data.size())) {
            if (j.failed) *j.failed = true;
        }
        bool notify = false;
        {
            std::lock_guard lk(m_);
            LaneState& l = lanes_[lane];
            l.bytes -= j.data.size();
            l.busy = false;
            if (j.file && j.data.capacity() <= kBlock && spare_.size() < kSpare) {  // keep the buffer for the next job
                j.data.clear();
                spare_.push_back(std::move(j.data));
            }
            if (l.wasFull && l.bytes <= laneBytes_ / 2) {
                l.wasFull = false;
                notify = true;
            }
            if (!l.jobs.empty()) {
                ready_.push_back(lane);
                cv_.notify_one();
            } else if (l.bytes == 0 && !l.wasFull) {
                lanes_.erase(lane);
            }
        }
        if (notify && drained_) drained_();
    }
}

}  // namespace fdl

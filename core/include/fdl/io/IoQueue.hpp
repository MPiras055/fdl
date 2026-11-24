#pragma once
// Disk work for the engine, off the network thread: transfers only copy received data into
// this queue, so a slow disk (USB stick, NAS) can't stall them.
//
// Work is queued per *lane* (one per download). A lane is strictly ordered — a sidecar
// written after some data is on disk after that data, the rename happens after the last
// write — and has its own byte budget, while different lanes run in parallel on a few
// threads. So a download to a slow disk only ever slows itself. Contiguous writes to the
// same file are collected into 1 MiB blocks while they're queued.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "fdl/platform/File.hpp"

namespace fdl {

class IoQueue {
public:
    using Lane = std::int64_t;

    // `drained` is called (on an I/O thread) when a lane that was full drops below its
    // low-water mark, so the transfers paused on it can continue.
    explicit IoQueue(std::function<void()> drained, std::size_t laneBytes = std::size_t{32} << 20, int threads = 4);
    ~IoQueue();  // finishes all queued work, then stops
    IoQueue(const IoQueue&) = delete;
    IoQueue& operator=(const IoQueue&) = delete;

    // Queues a write. False (nothing queued) if the lane is over its budget: the caller
    // pauses the transfer and retries once `drained` fires (`force` skips the check, for data
    // that is in memory anyway). `failed` is set if it can't be written; later work holding
    // the same flag is skipped.
    bool write(Lane lane, const std::shared_ptr<File>& file, std::int64_t offset, const char* data, std::size_t len,
               const std::shared_ptr<std::atomic<bool>>& failed, bool force = false);
    bool write(Lane lane, const std::shared_ptr<File>& file, std::int64_t offset, std::string&& data,
               const std::shared_ptr<std::atomic<bool>>& failed, bool force = false);
    // Writes `data` as the whole file `path` (via a temporary file and a rename, so the
    // file never exists half-written). Counts against the budget but is never refused.
    void writeFile(Lane lane, const std::filesystem::path& path, std::string&& data,
                   const std::shared_ptr<std::atomic<bool>>& failed);
    // Any other disk work, in order with the lane's writes.
    void post(Lane lane, std::function<void()> job);

    bool hasRoom(Lane lane) const;  // below the lane's low-water mark

private:
    struct Job {
        std::shared_ptr<File> file;  // null: a whole-file write (`path`) or a generic job (`fn`)
        std::filesystem::path path;
        std::int64_t offset = 0;
        std::string data;
        std::shared_ptr<std::atomic<bool>> failed;
        std::function<void()> fn;
    };
    struct LaneState {
        std::deque<Job> jobs;
        std::size_t bytes = 0;  // queued data
        bool busy = false;      // a thread is working on it
        bool wasFull = false;
    };
    bool tryReserve(Lane lane, std::size_t len, bool force);
    std::string takeBuffer(std::size_t len);  // under m_
    void push(Lane lane, Job&& j);
    void run();

    const std::size_t laneBytes_;
    std::function<void()> drained_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::map<Lane, LaneState> lanes_;
    std::deque<Lane> ready_;  // lanes with work and no thread on them
    std::vector<std::string> spare_;  // emptied write buffers, kept for reuse
    bool stop_ = false;
    std::vector<std::thread> threads_;
};

}  // namespace fdl

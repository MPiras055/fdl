#pragma once
// One role of the engine's thread pool: a fixed set of named threads created with the engine,
// sharing one job queue, joined at shutdown. The engine has a "probe" pool (HTTP probes, HLS
// playlists, yt-dlp lookups) and a "post" pool (checksums, extraction); disk work has its
// own (IoQueue) and transfers run on the network thread.
//
// Jobs receive the thread's std::stop_token: at shutdown queued jobs are dropped and running
// ones are asked to stop, so a job doing blocking work must check it (or pass it on - the
// HTTP helpers and runProcess do). Background jobs (prefetches) run only when no normal job
// is waiting; if too many pile up, the oldest are dropped.
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace fdl {

class WorkerPool {
public:
    enum class Priority { Normal, Background };
    using Job = std::function<void(const std::stop_token&)>;

    WorkerPool(std::string name, int threads, std::size_t maxBackground = 16);
    ~WorkerPool();  // stop()
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    void submit(Job job, Priority priority = Priority::Normal);
    void stop();                 // drop queued jobs, ask running ones to stop, join (idempotent)
    std::size_t pending() const; // queued, not yet running

private:
    void run(const std::stop_token& stop);

    const std::string name_;
    const std::size_t maxBackground_;
    mutable std::mutex m_;
    std::condition_variable_any cv_;
    std::deque<Job> normal_, background_;
    bool stopping_ = false;
    std::vector<std::jthread> threads_;  // last: started after everything above exists
};

}  // namespace fdl

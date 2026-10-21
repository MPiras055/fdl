#include "fdl/engine/WorkerPool.hpp"

#include <algorithm>

#include "fdl/platform/Thread.hpp"

namespace fdl {

WorkerPool::WorkerPool(std::string name, int threads, std::size_t maxBackground)
    : name_(std::move(name)), maxBackground_(maxBackground) {
    for (int i = 0; i < std::max(1, threads); ++i) threads_.emplace_back([this](const std::stop_token& st) { run(st); });
}

WorkerPool::~WorkerPool() { stop(); }

void WorkerPool::submit(Job job, Priority priority) {
    {
        std::lock_guard lk(m_);
        if (stopping_) return;
        if (priority == Priority::Normal) {
            normal_.push_back(std::move(job));
        } else {
            background_.push_back(std::move(job));
            if (background_.size() > maxBackground_) background_.pop_front();  // the oldest guess is the least useful
        }
    }
    cv_.notify_one();
}

void WorkerPool::stop() {
    {
        std::lock_guard lk(m_);
        if (stopping_) return;
        stopping_ = true;
        normal_.clear();
        background_.clear();
    }
    for (auto& t : threads_) t.request_stop();  // wakes waiting threads; running jobs see their token
    for (auto& t : threads_)
        if (t.joinable()) t.join();
}

std::size_t WorkerPool::pending() const {
    std::lock_guard lk(m_);
    return normal_.size() + background_.size();
}

void WorkerPool::run(const std::stop_token& stop) {
    platform::setThreadName(name_.c_str());
    for (;;) {
        Job job;
        {
            std::unique_lock lk(m_);
            cv_.wait(lk, stop, [&] { return !normal_.empty() || !background_.empty(); });
            if (stop.stop_requested()) return;
            auto& q = !normal_.empty() ? normal_ : background_;
            job = std::move(q.front());
            q.pop_front();
        }
        job(stop);
    }
}

}  // namespace fdl

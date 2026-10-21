#pragma once
#include <chrono>
#include <cstdint>
#include <deque>

namespace fdl {

// Transfer rate over a sliding time window: steadier than per-tick deltas, which swing
// wildly with bursty servers, chunked transfers and the speed limiter.
class SpeedMeter {
public:
    using Clock = std::chrono::steady_clock;

    explicit SpeedMeter(std::chrono::milliseconds window = std::chrono::seconds(5)) : window_(window) {}

    // `total` is the running byte count; a decrease (new stream/restart) resets the meter.
    void sample(std::int64_t total, Clock::time_point now = Clock::now()) {
        if (!samples_.empty() && total < samples_.back().bytes) samples_.clear();
        samples_.push_back({now, total});
        while (samples_.size() > 2 && now - samples_[1].t >= window_) samples_.pop_front();
    }

    double bytesPerSecond() const {
        if (samples_.size() < 2) return 0;
        auto dt = std::chrono::duration<double>(samples_.back().t - samples_.front().t).count();
        return dt < 0.2 ? 0 : static_cast<double>(samples_.back().bytes - samples_.front().bytes) / dt;
    }

    void reset() { samples_.clear(); }

private:
    struct Sample {
        Clock::time_point t;
        std::int64_t bytes;
    };
    std::chrono::milliseconds window_;
    std::deque<Sample> samples_;
};

}  // namespace fdl

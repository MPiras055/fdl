#pragma once
#include <array>
#include <chrono>
#include <cstdint>

namespace fdl {

// Transfer rate over a sliding time window: steadier than per-tick deltas, which swing
// wildly with bursty servers, chunked transfers and the speed limiter. Fixed size and never
// allocates: it keeps at most 16 points, spaced far enough apart to cover the whole window.
class SpeedMeter {
public:
    using Clock = std::chrono::steady_clock;

    explicit SpeedMeter(std::chrono::milliseconds window = std::chrono::seconds(5))
        : window_(window), step_(window / (kCap - 2)) {}

    // `total` is the running byte count; a decrease (new stream/restart) resets the meter.
    void sample(std::int64_t total, Clock::time_point now = Clock::now()) {
        if (n_ && total < at(n_ - 1).bytes) n_ = 0;
        if (n_ >= 2 && now - at(n_ - 2).t < step_) {
            at(n_ - 1) = {now, total};  // too close to the last kept point: just refresh the newest
        } else {
            if (n_ == kCap) popFront();
            at(n_++) = {now, total};
        }
        while (n_ > 2 && now - at(1).t >= window_) popFront();
    }

    double bytesPerSecond() const {
        if (n_ < 2) return 0;
        auto dt = std::chrono::duration<double>(at(n_ - 1).t - at(0).t).count();
        return dt < 0.2 ? 0 : static_cast<double>(at(n_ - 1).bytes - at(0).bytes) / dt;
    }

    void reset() { n_ = 0; }

private:
    static constexpr std::size_t kCap = 16;
    struct Sample {
        Clock::time_point t;
        std::int64_t bytes = 0;
    };
    Sample& at(std::size_t i) { return buf_[(head_ + i) % kCap]; }
    const Sample& at(std::size_t i) const { return buf_[(head_ + i) % kCap]; }
    void popFront() {
        head_ = (head_ + 1) % kCap;
        --n_;
    }

    std::chrono::milliseconds window_, step_;
    std::array<Sample, kCap> buf_{};
    std::size_t head_ = 0, n_ = 0;
};

}  // namespace fdl

#pragma once
// The global speed limit: a token bucket shared by all downloads. Every byte received costs
// a token; refill() adds `rate` tokens per second (at most 0.1 s worth). Tokens may go
// negative by one chunk, so a chunk is never stuck forever. Engine thread only.
#include <chrono>
#include <cstdint>

namespace fdl {

class Limiter {
public:
    using Clock = std::chrono::steady_clock;

    void setRate(std::int64_t bytesPerSecond) { rate_ = bytesPerSecond; }
    bool active() const { return rate_ > 0; }
    bool hasTokens() const { return !active() || tokens_ > 0; }
    void consume(std::size_t bytes) {
        if (active()) tokens_ -= static_cast<double>(bytes);
    }
    void refill(Clock::time_point now);
    // How long the engine may sleep while requests wait for tokens: until a useful amount
    // (20 ms of the rate, at least 64 KiB) is there - waking for less just pauses them again.
    // Nothing waiting: socket activity wakes it anyway, so the normal 100 ms tick.
    int waitMs(bool anyWaiting) const;

private:
    std::int64_t rate_ = 0;  // bytes/s, 0 = off
    double tokens_ = 0;
    Clock::time_point last_ = Clock::now();
};

}  // namespace fdl

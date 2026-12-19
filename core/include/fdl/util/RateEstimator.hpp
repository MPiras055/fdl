#pragma once
// The speed and the time left that people read. The raw SpeedMeter (a few seconds' window) is
// right for deciding how many connections to use, but its numbers swing from one report to the
// next. This estimator keeps what is shown calm:
//  * the rate is an exponential moving average of the transfer rate (time constant ~6 s), so a
//    burst or a short stall moves it a little, a lasting change moves it for good;
//  * the time left counts down by itself between calls, and is only corrected when the
//    estimate has really moved (more than ~15 % or 4 s), then eased towards the new value.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace fdl {

class RateEstimator {
public:
    using Clock = std::chrono::steady_clock;

    explicit RateEstimator(double rateTauSeconds = 6.0, double etaTauSeconds = 8.0)
        : rateTau_(rateTauSeconds), etaTau_(etaTauSeconds) {}

    // `total` is the running byte count. A decrease (restart) resets the estimator.
    void sample(std::int64_t total, Clock::time_point now) {
        if (!started_ || total < last_) {
            started_ = true;
            last_ = total;
            lastAt_ = now;
            rate_ = 0;
            haveRate_ = false;
            etaShown_ = -1;
            return;
        }
        const double dt = seconds(now - lastAt_);
        if (dt < 0.2) return;  // too soon for a meaningful rate: keep accumulating
        const double inst = static_cast<double>(total - last_) / dt;
        if (!haveRate_) {
            rate_ = inst;
            haveRate_ = true;
        } else {
            // A stall is believed faster than a burst: after a few silent seconds the shown rate drops.
            const double tau = inst < rate_ * 0.1 ? rateTau_ / 3 : rateTau_;
            const double a = 1.0 - std::exp(-dt / tau);
            rate_ += (inst - rate_) * a;
        }
        last_ = total;
        lastAt_ = now;
    }

    double bytesPerSecond() const { return haveRate_ ? rate_ : 0.0; }

    // Seconds left for `remaining` bytes, or -1 if unknown. Call as often as you like.
    double eta(std::int64_t remaining, Clock::time_point now) {
        if (!haveRate_ || rate_ < 1.0 || remaining < 0) {
            etaShown_ = -1;
            return -1;
        }
        const double target = static_cast<double>(remaining) / rate_;
        if (etaShown_ < 0) {
            etaShown_ = target;
        } else {
            etaShown_ = std::max(0.0, etaShown_ - seconds(now - etaAt_));  // counts down by itself
            const double off = std::abs(target - etaShown_);
            if (off > std::max(4.0, 0.15 * etaShown_)) {  // really different: ease over to it
                const double a = 1.0 - std::exp(-seconds(now - etaAt_) / etaTau_);
                etaShown_ += (target - etaShown_) * std::clamp(a, 0.0, 1.0);
            }
        }
        etaAt_ = now;
        return etaShown_;
    }

    void reset() {
        started_ = false;
        haveRate_ = false;
        rate_ = 0;
        etaShown_ = -1;
    }

private:
    static double seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }

    double rateTau_, etaTau_;
    bool started_ = false, haveRate_ = false;
    std::int64_t last_ = 0;
    Clock::time_point lastAt_{}, etaAt_{};
    double rate_ = 0;
    double etaShown_ = -1;
};

}  // namespace fdl

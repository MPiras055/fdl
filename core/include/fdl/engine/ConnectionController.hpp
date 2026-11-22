#pragma once
#include <algorithm>
#include <cmath>

namespace fdl {

class ConnectionController {
public:
    static constexpr double kC = 0.4;             // Tuned for connection-level granularity
    static constexpr double kBetaError = 0.7;     // Server push-back (429/503)
    static constexpr double kBetaPlateau = 0.85;  // Throughput stopped improving
    static constexpr double kImproveRatio = 1.05; // 5% throughput increase required

    // `plateauBackoff` = false: for many small independent requests (HLS fragments), where
    // a flat throughput means the link is full, not that connections stopped helping. Only
    // server push-back shrinks the window then, and it regrows by one per update.
    explicit ConnectionController(int maxConns = 8, int initial = 2, bool plateauBackoff = true)
        : max_(std::max(1, maxConns)),
          cwnd_(std::clamp(initial, 1, std::max(1, maxConns))),
          plateau_(plateauBackoff) {}

    [[nodiscard]] int target() const noexcept {
        return std::max(1, static_cast<int>(std::lround(cwnd_)));
    }

    [[nodiscard]] bool inSlowStart() const noexcept { return slowStart_; }
    [[nodiscard]] double wmax() const noexcept { return wmax_; }

    void update(double speed, int errors, int active, double now) {
        if (errors > 0) {
            backoff(kBetaError, now);
            lastSpeed_ = speed;
            return;
        }

        const bool saturated = active >= target();
        if (!plateau_) {
            if (saturated) cwnd_ = std::min(max_, cwnd_ + 1.0);
            lastSpeed_ = speed;
            return;
        }
        const bool improved = (lastSpeed_ <= 0.0) || (speed >= lastSpeed_ * kImproveRatio);

        if (slowStart_) {
            if (saturated) {
                if (!improved) {
                    flat_++;
                    // Require 2 consecutive flat intervals to prevent premature exit on noise
                    if (flat_ >= 2) {
                        backoff(0.5, now);
                    }
                } else {
                    flat_ = 0;
                    cwnd_ = std::min(max_, cwnd_ * 2.0);
                    if (cwnd_ >= max_) {
                        // Reached ceiling, switch cleanly to CUBIC
                        wmax_ = max_;
                        k_ = 0.0;
                        epoch_ = now;
                        slowStart_ = false;
                    }
                }
            }
        } else {
            if (saturated && !improved) {
                flat_++;
                if (flat_ >= 2) {
                    backoff(kBetaPlateau, now);
                }
            } else {
                flat_ = 0;
                if (saturated) {
                    // CUBIC function: W(t) = C * (t - K)^3 + Wmax
                    const double t = now - epoch_;
                    const double offset = t - k_;
                    const double w = kC * (offset * offset * offset) + wmax_;
                    
                    // Clamp to valid operating range [1.0, max_]
                    cwnd_ = std::clamp(w, 1.0, max_);
                }
            }
        }

        lastSpeed_ = speed;
    }

private:
    void backoff(double beta, double now) noexcept {
        wmax_ = cwnd_;
        cwnd_ = std::max(1.0, cwnd_ * beta);
        // Precompute K once per epoch
        k_ = std::cbrt((wmax_ - cwnd_) / kC);
        epoch_ = now;
        slowStart_ = false;
        flat_ = 0;
    }

    double max_;
    double cwnd_;
    double wmax_ = 0.0;
    double k_ = 0.0;
    double epoch_ = 0.0;
    double lastSpeed_ = 0.0;
    bool plateau_ = true;
    bool slowStart_ = true;
    int flat_ = 0;
};

}  // namespace fdl
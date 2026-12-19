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
    static constexpr double kProbeGain = 1.04;    // a probe step must add this much throughput
    static constexpr double kProbeStep = 2.0;
    static constexpr int kHoldUpdates = 3;        // updates to wait after a probe that didn't pay off

    // `plateauBackoff` = false: for many small independent requests (HLS fragments), where
    // a flat throughput means the link is full, not that connections stopped helping. Only
    // server push-back shrinks the window then, and it regrows by one per update.
    //
    // `ceiling` > maxConns (many-small-requests mode only): when the window is full and the
    // link isn't, each request wastes its server's time-to-first-byte, so more requests in
    // flight raise throughput. The controller probes upward two at a time and keeps a step
    // only if throughput rose by at least kProbeGain; a flat link ends the probing for a
    // while (longer each time), and any push-back ends it for good.
    explicit ConnectionController(int maxConns = 8, int initial = 2, bool plateauBackoff = true, int ceiling = 0)
        : base_(std::max(1, maxConns)),
          max_(std::max(base_, static_cast<double>(ceiling))),
          cwnd_(std::clamp(initial, 1, std::max(1, maxConns))),
          plateau_(plateauBackoff) {}

    [[nodiscard]] int ceiling() const noexcept { return static_cast<int>(max_); }

    [[nodiscard]] int target() const noexcept {
        return std::max(1, static_cast<int>(std::lround(cwnd_)));
    }

    [[nodiscard]] bool inSlowStart() const noexcept { return slowStart_; }
    [[nodiscard]] double wmax() const noexcept { return wmax_; }

    void update(double speed, int errors, int active, double now) {
        if (errors > 0) {
            backoff(kBetaError, now);
            if (!plateau_) {  // the server objects to this many: no more probing
                max_ = base_;
                cwnd_ = std::min(cwnd_, max_);
            }
            probing_ = false;
            lastSpeed_ = speed;
            return;
        }

        const bool saturated = active >= target();
        if (!plateau_) {
            if (probing_) {  // was the last step up worth it?
                probing_ = false;
                if (speed < probeFrom_ * kProbeGain) {
                    cwnd_ = std::max(base_, cwnd_ - kProbeStep);
                    hold_ = kHoldUpdates << std::min(failedProbes_++, 4);
                }
            }
            if (hold_ > 0) --hold_;
            else if (saturated) {
                if (cwnd_ < base_) cwnd_ = std::min(base_, cwnd_ + 1.0);
                else if (cwnd_ < max_) {
                    probeFrom_ = speed;
                    cwnd_ = std::min(max_, cwnd_ + kProbeStep);
                    probing_ = true;
                }
            }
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

    double base_;  // what the user allows
    double max_;   // what probing may reach
    double cwnd_;
    double wmax_ = 0.0;
    double k_ = 0.0;
    double epoch_ = 0.0;
    double lastSpeed_ = 0.0;
    bool plateau_ = true;
    bool slowStart_ = true;
    int flat_ = 0;
    bool probing_ = false;
    double probeFrom_ = 0.0;
    int hold_ = 0;
    int failedProbes_ = 0;
};

}  // namespace fdl
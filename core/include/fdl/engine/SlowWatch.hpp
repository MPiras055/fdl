#pragma once
// Spots connections that have become much slower than they were, or than their siblings are.
//
// Why: many servers cap each connection, some only after a burst (the first megabytes of a
// connection are fast, then it is held to a trickle). A new connection gets a new burst, so the
// cure is to drop the slow one and continue its work on a fresh connection. The cap on a flat
// link is the same on every connection, so nothing is ever "much slower than usual" there and this
// stays quiet: it only fires when a connection falls far below what a *fresh* one of this
// download does (or below the middle of the running ones).
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include "fdl/engine/RequestPool.hpp"

namespace fdl {

class SlowWatch {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr double kSlowShare = 0.35;         // below this share of the usual speed = slow
    static constexpr double kMinGain = 1.2;            // replace only if a fresh connection saves this many seconds
    static constexpr double kNewConnectionCost = 0.3;  // seconds before data flows on a new connection
    static constexpr std::int64_t kMinLeft = 128 * 1024;
    static constexpr auto kEvery = std::chrono::milliseconds(250);  // at most one replacement this often

    // Every loop iteration, for each request in flight: `bytes` is a counter that grows as data
    // arrives (its absolute value doesn't matter; the request's `sampledBytes` starts at its
    // value when the request began).
    void sample(Request& r, std::int64_t bytes, Clock::time_point now) {
        const double dt = std::chrono::duration<double>(now - r.sampledAt).count();
        if (dt < 0.5) return;
        const double inst = static_cast<double>(bytes - r.sampledBytes) / dt;
        // A new request's first speed is what a fresh connection can do (kept as a slowly fading peak).
        if (!r.rateKnown && bytes > r.sampledBytes + 64 * 1024) fresh_ = std::max(inst, fresh_ * 0.9);
        r.lastInst = inst;
        r.slowStreak = r.rateKnown && inst < kSlowShare * usual_ ? r.slowStreak + 1 : 0;
        r.rate = r.rateKnown ? 0.5 * r.rate + 0.5 * inst : inst;
        r.rateKnown = r.rateKnown || bytes > r.sampledBytes;
        r.sampledBytes = bytes;
        r.sampledAt = now;
    }

    // The request worth replacing, or nullptr. `left(r)` = bytes it still has to receive (-1 =
    // unknown); `eligible(r)` = false to leave it alone. At most one per kEvery.
    template <class Left, class Eligible>
    Request* slowest(const std::vector<Request*>& active, Clock::time_point now, Left left, Eligible eligible) {
        if (now - last_ < kEvery) return nullptr;
        std::vector<double> rates;
        for (const Request* r : active)
            if (r->rateKnown && seconds(now - r->startedAt) >= 1.5) rates.push_back(r->rate);
        if (rates.size() < 2) return nullptr;
        std::nth_element(rates.begin(), rates.begin() + static_cast<std::ptrdiff_t>(rates.size() / 2), rates.end());
        usual_ = std::max(rates[rates.size() / 2], fresh_);  // the middle of the running ones, or what new ones start at

        Request* worst = nullptr;
        for (Request* r : active) {
            if (!r->rateKnown || r->slowStreak < 2 || seconds(now - r->startedAt) < 1.5 || !eligible(*r)) continue;
            const std::int64_t remaining = left(*r);
            if (remaining < kMinLeft) continue;
            const double current = std::max(std::min(r->rate, r->lastInst), 1.0);
            const double gain = static_cast<double>(remaining) * (1 / current - 1 / usual_) - kNewConnectionCost;
            if (gain >= kMinGain && (!worst || r->lastInst < worst->lastInst)) worst = r;
        }
        if (worst) last_ = now;
        return worst;
    }

private:
    static double seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }
    double fresh_ = 0;   // bytes/s a new request starts at (best lately)
    double usual_ = 0;   // bytes/s a connection of this download usually does
    Clock::time_point last_{};
};

}  // namespace fdl

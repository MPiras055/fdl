#include "fdl/engine/Limiter.hpp"

#include <algorithm>

namespace fdl {

void Limiter::refill(Clock::time_point now) {
    double dt = std::chrono::duration<double>(now - last_).count();
    last_ = now;
    if (!active()) return;
    tokens_ = std::min(tokens_ + dt * static_cast<double>(rate_), static_cast<double>(rate_) * 0.1);
}

int Limiter::waitMs(bool anyWaiting) const {
    if (!active() || !anyWaiting) return 100;
    double quantum = std::max(64.0 * 1024, static_cast<double>(rate_) / 50);  // 20 ms of the rate
    double s = (quantum - tokens_) / static_cast<double>(rate_);
    return std::clamp(static_cast<int>(s * 1000) + 1, 1, 100);
}

}  // namespace fdl

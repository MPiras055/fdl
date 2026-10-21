#include "fdl/model/Schedule.hpp"

#include "fdl/platform/Time.hpp"

namespace fdl {

bool Schedule::allows(const std::tm& t) const {
    if (!enabled) return true;
    int m = t.tm_hour * 60 + t.tm_min;
    if (startMinute == stopMinute) return true;
    if (startMinute < stopMinute) return m >= startMinute && m < stopMinute;
    return m >= startMinute || m < stopMinute;  // wraps past midnight
}

bool Schedule::allowsNow() const {
    if (!enabled) return true;
    return allows(platform::localTime(std::time(nullptr)));
}

}  // namespace fdl

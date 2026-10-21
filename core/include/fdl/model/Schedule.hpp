#pragma once
#include <ctime>

namespace fdl {

// Daily time window during which queued downloads may run.
struct Schedule {
    bool enabled = false;
    int startMinute = 2 * 60;  // minutes after local midnight
    int stopMinute = 7 * 60;   // window may wrap past midnight (start > stop)

    bool allows(const std::tm& localTime) const;
    bool allowsNow() const;
};

}  // namespace fdl

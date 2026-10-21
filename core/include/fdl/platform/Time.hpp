#pragma once
// Thread-safe local time. Implemented in platform/{posix,win32}/Time.cpp.
#include <ctime>

namespace fdl::platform {

std::tm localTime(std::time_t t);

}  // namespace fdl::platform

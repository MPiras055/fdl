#include "fdl/platform/Time.hpp"

namespace fdl::platform {

std::tm localTime(std::time_t t) {
    std::tm out{};
    localtime_r(&t, &out);
    return out;
}

}  // namespace fdl::platform

#include "fdl/platform/Thread.hpp"

#include <string>

#include <windows.h>

namespace fdl::platform {

void setThreadName(const char* name) {
    std::wstring w(name, name + std::char_traits<char>::length(name));
    SetThreadDescription(GetCurrentThread(), w.c_str());
}

}  // namespace fdl::platform

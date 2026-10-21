#pragma once
// Names the calling thread ("fdl-net", "fdl-probe", ...), so `top -H`, perf and debuggers
// show what each one is. Implemented in platform/{linux,macos,win32}/Thread.cpp.

namespace fdl::platform {

void setThreadName(const char* name);  // at most 15 characters on Linux

}  // namespace fdl::platform

#pragma once
// Native messaging is binary (length-prefixed JSON): stdin/stdout must not translate line
// endings. platform/posix/Stdio.cpp (nothing to do), platform/win32/Stdio.cpp.

namespace fdl::platform {

void setBinaryStdio();

}  // namespace fdl::platform

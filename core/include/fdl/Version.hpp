#pragma once
// The running version, from the VERSION file at the repository root (set by CMake).
namespace fdl {
#ifndef FDL_VERSION
#define FDL_VERSION "0.0.0"
#endif
inline constexpr const char* kVersion = FDL_VERSION;
}  // namespace fdl

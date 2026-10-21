#pragma once
// Per-user folders. defaultDownloadDir() and configDir() (declared in fdl/Settings.hpp)
// are implemented in platform/{linux,macos,win32}/Paths.cpp.
#include <cstdlib>
#include <filesystem>

namespace fdl::platform {

// An environment variable as a path; empty if unset.
inline std::filesystem::path envPath(const char* name) {
    const char* v = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read-only use
    return v && *v ? std::filesystem::path(v) : std::filesystem::path();
}

// $HOME or %USERPROFILE%; the current directory as a last resort.
inline std::filesystem::path homeDir(const char* var) {
    auto p = envPath(var);
    return p.empty() ? std::filesystem::current_path() : p;
}

}  // namespace fdl::platform

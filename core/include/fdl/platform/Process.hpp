#pragma once
// Running a helper program (yt-dlp) and collecting its output. Implemented in
// platform/posix/Process.cpp (posix_spawn + pipes) and platform/win32/Process.cpp.
#include <chrono>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace fdl::platform {

struct ProcessResult {
    bool started = false;
    std::string startError;  // why not, when !started (the OS's message)
    bool timedOut = false;
    bool cancelled = false;  // `stop` was requested
    int exitCode = -1;       // -1 if it didn't exit normally
    std::string out, err;    // everything it wrote to stdout / stderr
};

// Runs `exe` with `args` (stdin: nothing), waits for it to finish, and kills it after
// `timeout` or as soon as `stop` is requested.
ProcessResult runProcess(const std::filesystem::path& exe, const std::vector<std::string>& args,
                         std::chrono::milliseconds timeout, const std::stop_token& stop = {});

// `name` in PATH, then in `extraDirs` (GUI sessions often lack ~/.local/bin and the like in
// PATH); empty if not found.
std::filesystem::path findExecutable(std::string_view name, const std::vector<std::filesystem::path>& extraDirs = {});

}  // namespace fdl::platform

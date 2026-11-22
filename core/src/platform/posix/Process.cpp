#include "fdl/platform/Process.hpp"

#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace fdl::platform {

namespace {

bool makePipe(int fds[2]) {
    if (::pipe(fds) != 0) return false;
    for (int i = 0; i < 2; ++i) ::fcntl(fds[i], F_SETFD, FD_CLOEXEC);  // not inherited by other children
    return true;
}

}  // namespace

ProcessResult runProcess(const std::filesystem::path& exe, const std::vector<std::string>& args,
                         std::chrono::milliseconds timeout, const std::stop_token& stop) {
    ProcessResult r;
    int out[2], err[2];
    if (!makePipe(out)) return r;
    if (!makePipe(err)) {
        ::close(out[0]);
        ::close(out[1]);
        return r;
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_adddup2(&fa, err[1], 2);

    std::string exePath = exe.string();
    std::vector<char*> argv{exePath.data()};
    std::vector<std::string> copies(args);
    for (auto& a : copies) argv.push_back(a.data());
    argv.push_back(nullptr);

    pid_t pid = 0;
    int rc = posix_spawn(&pid, exePath.c_str(), &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    ::close(out[1]);
    ::close(err[1]);
    if (rc != 0) {
        r.startError = std::strerror(rc);
        ::close(out[0]);
        ::close(err[0]);
        return r;
    }
    r.started = true;

    auto deadline = std::chrono::steady_clock::now() + timeout;
    pollfd fds[2] = {{out[0], POLLIN, 0}, {err[0], POLLIN, 0}};
    std::string* sinks[2] = {&r.out, &r.err};
    int open = 2;
    char buf[64 * 1024];
    while (open > 0) {
        if (stop.stop_requested()) r.cancelled = true;
        if (std::chrono::steady_clock::now() >= deadline) r.timedOut = true;
        if (r.cancelled || r.timedOut) {
            ::kill(pid, SIGKILL);
            break;
        }
        if (::poll(fds, 2, 100) < 0 && errno != EINTR) break;  // 100 ms: how quickly a stop is noticed
        for (int i = 0; i < 2; ++i) {
            if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            ssize_t n = ::read(fds[i].fd, buf, sizeof buf);
            if (n > 0) {
                sinks[i]->append(buf, static_cast<std::size_t>(n));
            } else if (n == 0 || errno != EINTR) {
                ::close(fds[i].fd);
                fds[i].fd = -1;  // poll() ignores negative fds
                --open;
            }
        }
    }
    for (auto& f : fds)
        if (f.fd >= 0) ::close(f.fd);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status) && !r.cancelled && !r.timedOut) r.exitCode = WEXITSTATUS(status);
    return r;
}

std::filesystem::path findExecutable(std::string_view name, const std::vector<std::filesystem::path>& extraDirs) {
    std::vector<std::filesystem::path> dirs;
    if (const char* path = std::getenv("PATH")) {  // NOLINT(concurrency-mt-unsafe): read-only use
        std::string_view p(path);
        for (std::size_t start = 0; start <= p.size();) {
            auto end = p.find(':', start);
            if (end == std::string_view::npos) end = p.size();
            if (end > start) dirs.emplace_back(p.substr(start, end - start));
            start = end + 1;
        }
    }
    dirs.insert(dirs.end(), extraDirs.begin(), extraDirs.end());
    for (const auto& d : dirs) {
        auto candidate = d / name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec) && ::access(candidate.c_str(), X_OK) == 0) return candidate;
    }
    return {};
}

}  // namespace fdl::platform

#include "fdl/platform/Process.hpp"

#include <cstdlib>
#include <thread>

#include <windows.h>

namespace fdl::platform {

namespace {

std::wstring quote(const std::wstring& a) {  // CommandLineToArgvW rules
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring q = L"\"";
    for (std::size_t i = 0; i < a.size(); ++i) {
        std::size_t backslashes = 0;
        while (i < a.size() && a[i] == L'\\') ++i, ++backslashes;
        if (i == a.size()) q.append(backslashes * 2, L'\\');
        else if (a[i] == L'"') q.append(backslashes * 2 + 1, L'\\').push_back(L'"');
        else q.append(backslashes, L'\\').push_back(a[i]);
    }
    return q + L"\"";
}

std::wstring widen(const std::string& s) { return std::filesystem::path(s).wstring(); }

void drain(HANDLE h, std::string& sink) {
    char buf[64 * 1024];
    DWORD n = 0;
    while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) sink.append(buf, n);
}

}  // namespace

ProcessResult runProcess(const std::filesystem::path& exe, const std::vector<std::string>& args,
                         std::chrono::milliseconds timeout, const std::stop_token& stop) {
    ProcessResult r;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE outR, outW, errR, errW;
    if (!CreatePipe(&outR, &outW, &sa, 0)) return r;
    if (!CreatePipe(&errR, &errW, &sa, 0)) {
        CloseHandle(outR);
        CloseHandle(outW);
        return r;
    }
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);
    std::wstring cmd = quote(exe.wstring());
    for (const auto& a : args) cmd += L" " + quote(widen(a));
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = outW;
    si.hStdError = errW;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                             nullptr, &si, &pi);
    CloseHandle(outW);
    CloseHandle(errW);
    if (!ok) {
        CloseHandle(outR);
        CloseHandle(errR);
        return r;
    }
    r.started = true;
    std::thread outReader(drain, outR, std::ref(r.out)), errReader(drain, errR, std::ref(r.err));
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (WaitForSingleObject(pi.hProcess, 100) == WAIT_TIMEOUT) {
        if (stop.stop_requested()) r.cancelled = true;
        if (std::chrono::steady_clock::now() >= deadline) r.timedOut = true;
        if (r.cancelled || r.timedOut) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, INFINITE);
            break;
        }
    }
    outReader.join();
    errReader.join();
    DWORD code = 0;
    if (!r.cancelled && !r.timedOut && GetExitCodeProcess(pi.hProcess, &code)) r.exitCode = static_cast<int>(code);
    CloseHandle(outR);
    CloseHandle(errR);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return r;
}

std::filesystem::path findExecutable(std::string_view name, const std::vector<std::filesystem::path>& extraDirs) {
    std::vector<std::filesystem::path> dirs;
    if (const char* path = std::getenv("PATH")) {  // NOLINT(concurrency-mt-unsafe): read-only use
        std::string_view p(path);
        for (std::size_t start = 0; start <= p.size();) {
            auto end = p.find(';', start);
            if (end == std::string_view::npos) end = p.size();
            if (end > start) dirs.emplace_back(p.substr(start, end - start));
            start = end + 1;
        }
    }
    dirs.insert(dirs.end(), extraDirs.begin(), extraDirs.end());
    for (const auto& d : dirs)
        for (const char* ext : {"", ".exe"}) {
            auto candidate = d / (std::string(name) + ext);
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
        }
    return {};
}

}  // namespace fdl::platform

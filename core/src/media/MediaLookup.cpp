#include "fdl/media/MediaLookup.hpp"

#include <sstream>

#include "fdl/engine/WorkerPool.hpp"
#include "fdl/media/Cookies.hpp"
#include "fdl/platform/Paths.hpp"
#include "fdl/platform/Process.hpp"
#include "fdl/platform/TempFile.hpp"

namespace fs = std::filesystem;

namespace fdl {

namespace {
constexpr auto kCacheTime = std::chrono::minutes(20);  // stream URLs live for hours; this is plenty
constexpr auto kTimeout = std::chrono::seconds(90);
constexpr auto kRequeueAfter = std::chrono::seconds(30);  // a queued prefetch may have been dropped
}  // namespace

fs::path findYtdlp() {
    auto home = platform::envPath("HOME");
    if (home.empty()) home = platform::envPath("USERPROFILE");
    return platform::findExecutable("yt-dlp", {home / ".local" / "bin", "/usr/local/bin", "/opt/homebrew/bin"});
}

MediaLookupResult runMediaLookup(const fs::path& ytdlp, const std::string& url, const MediaContext& ctx,
                                 const std::stop_token& stop) {
    if (ytdlp.empty()) return {std::nullopt, "yt-dlp is not installed"};
    std::vector<std::string> args{"-J", "--no-playlist", "--no-warnings"};
    if (!ctx.referrer.empty()) args.insert(args.end(), {"--referer", ctx.referrer});
    if (!ctx.userAgent.empty()) args.insert(args.end(), {"--user-agent", ctx.userAgent});
    fs::path cookies;
    if (auto text = netscapeCookies(ctx.cookiesJson); !text.empty()) {
        cookies = platform::writePrivateTempFile("fdl-cookies-", ".txt", text);
        if (!cookies.empty()) args.insert(args.end(), {"--cookies", cookies.string()});
    }
    args.insert(args.end(), {"--", url});
    auto p = platform::runProcess(ytdlp, args, kTimeout, stop);
    std::error_code ec;
    if (!cookies.empty()) fs::remove(cookies, ec);  // don't leave the session lying around

    if (!p.started) return {std::nullopt, "cannot start yt-dlp"};
    if (p.cancelled) return {std::nullopt, "cancelled"};
    if (p.timedOut) return {std::nullopt, "yt-dlp took too long"};
    if (p.exitCode != 0) {
        std::string error;
        std::istringstream lines(p.err);
        for (std::string line; std::getline(lines, line);)
            if (line.starts_with("ERROR:")) error = line.substr(line.find_first_not_of(' ', 6));
        return {std::nullopt, error.empty() ? "yt-dlp failed (exit code " + std::to_string(p.exitCode) + ")" : error};
    }
    std::string error;
    auto info = parseYtdlpJson(p.out, &error);
    return {std::move(info), error};
}

MediaLookups::MediaLookups(WorkerPool& pool, fs::path ytdlp) : pool_(pool), ytdlp_(std::move(ytdlp)) {}

void MediaLookups::lookup(const std::string& url, const MediaContext& ctx, bool fresh, Callback done) {
    std::unique_lock lk(m_);
    if (!fresh)
        if (auto it = cache_.find(url); it != cache_.end() && Clock::now() - it->second.first < kCacheTime) {
            MediaLookupResult r{it->second.second, {}};
            lk.unlock();
            return done(r);
        }
    auto [it, created] = pending_.try_emplace(url);
    it->second.callbacks.push_back(std::move(done));
    if (created) it->second.ctx = ctx;
    bool needsJob = created || !it->second.running;  // a queued prefetch may sit behind others, or be dropped
    lk.unlock();
    if (needsJob) submit(url, false);
}

void MediaLookups::prefetch(const std::string& url, const MediaContext& ctx) {
    {
        std::lock_guard lk(m_);
        if (auto it = cache_.find(url); it != cache_.end() && Clock::now() - it->second.first < kCacheTime) return;
        auto [it, created] = pending_.try_emplace(url);
        if (!created && (it->second.running || Clock::now() - it->second.queuedAt < kRequeueAfter)) return;
        it->second.ctx = ctx;
    }
    submit(url, true);
}

int MediaLookups::runs() const {
    std::lock_guard lk(m_);
    return runs_;
}

void MediaLookups::submit(const std::string& url, bool background) {
    {
        std::lock_guard lk(m_);
        pending_[url].queuedAt = Clock::now();
    }
    pool_.submit([this, url](const std::stop_token& stop) { run(url, stop); },
                 background ? WorkerPool::Priority::Background : WorkerPool::Priority::Normal);
}

void MediaLookups::run(const std::string& url, const std::stop_token& stop) {
    MediaContext ctx;
    {
        std::lock_guard lk(m_);
        auto it = pending_.find(url);
        if (it == pending_.end() || it->second.running) return;  // done meanwhile, or another job has it
        it->second.running = true;
        ctx = it->second.ctx;
        ++runs_;
    }
    auto result = runMediaLookup(ytdlp_.empty() ? findYtdlp() : ytdlp_, url, ctx, stop);
    std::vector<Callback> callbacks;
    {
        std::lock_guard lk(m_);
        if (result.info) cache_[url] = {Clock::now(), *result.info};
        auto it = pending_.find(url);
        if (it != pending_.end()) {
            callbacks = std::move(it->second.callbacks);
            pending_.erase(it);
        }
    }
    for (auto& cb : callbacks) cb(result);  // outside the lock: a callback may look up again
}

}  // namespace fdl

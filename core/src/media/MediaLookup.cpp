#include "fdl/media/MediaLookup.hpp"

#include <mutex>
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

namespace {

std::string ytdlpError(const platform::ProcessResult& p) {
    std::string error;
    std::istringstream lines(p.err);
    for (std::string line; std::getline(lines, line);)
        if (line.starts_with("ERROR:")) error = line.substr(line.find_first_not_of(' ', 6));
    return error.empty() ? "yt-dlp failed (exit code " + std::to_string(p.exitCode) + ")" : error;
}

// Sites answer a Python client that claims to be a browser (the browser's User-Agent over
// yt-dlp's own TLS fingerprint) with 403/410 or a challenge page.
bool looksBlocked(const std::string& error) {
    return error.find("HTTP Error 4") != std::string::npos || error.find("Unable to download webpage") != std::string::npos;
}

}  // namespace

namespace {

bool isYoutube(const std::string& url) {
    return url.find("youtube.com/") != std::string::npos || url.find("youtu.be/") != std::string::npos ||
           url.find("youtube-nocookie.com/") != std::string::npos;
}

// What YouTube answers when yt-dlp's client emulation is out of date (it changes every few
// weeks) or the session it was given is stale. A newer yt-dlp is the cure for all of them.
bool looksOutdated(const std::string& error) {
    for (const char* needle : {"Precondition check failed", "HTTP Error 400", "Requested format is not available", "nsig", "n challenge",
                               "Unable to extract", "player response", "Sign in to confirm", "This video is not available"})
        if (error.find(needle) != std::string::npos) return true;
    return false;
}

// `yt-dlp -U`, at most once in six hours per process. True if it ran (whatever it changed).
bool updateYtdlp(const fs::path& ytdlp, const std::stop_token& stop) {
    static std::mutex m;
    static std::chrono::steady_clock::time_point last{};
    std::lock_guard lock(m);
    const auto now = std::chrono::steady_clock::now();
    if (last != std::chrono::steady_clock::time_point{} && now - last < std::chrono::hours(6)) return false;
    last = now;
    auto p = platform::runProcess(ytdlp, {"-U"}, std::chrono::seconds(120), stop);
    return p.started && p.exitCode == 0;
}

}  // namespace

MediaLookupResult runMediaLookup(const fs::path& ytdlp, const std::string& url, const MediaContext& ctx,
                                 const std::stop_token& stop) {
    if (ytdlp.empty()) return {std::nullopt, "yt-dlp is not installed"};
    fs::path cookies;
    if (auto text = netscapeCookies(ctx.cookiesJson); !text.empty())
        cookies = platform::writePrivateTempFile("fdl-cookies-", ".txt", text);

    // Attempt 0 mimics the browser's request (its User-Agent, referrer, cookies). If the
    // site blocks that, retry as a real Chrome (curl_cffi, when yt-dlp has it), then as
    // plain yt-dlp: whichever the site accepts.
    // YouTube is different: its API clients (web, tv, ios...) each need their own User-Agent,
    // so one borrowed from the browser makes requests it rejects as malformed (HTTP 400,
    // "Precondition check failed"). yt-dlp is left alone there; cookies are the only thing
    // handed over, and if even they are refused, the last attempt goes without them.
    enum Attempt { AsBrowser, Impersonate, Plain, NoCookies, Count };
    const bool youtube = isYoutube(url);
    std::string firstError;
    MediaLookupResult last{std::nullopt, {}};
    bool updated = false, noJsRuntime = false;
    for (int attempt = youtube ? Plain : AsBrowser; attempt < Count; ++attempt) {
        if (attempt == NoCookies && (!youtube || cookies.empty())) break;
        // Only the stable core: skip YouTube's per-language auto-translated subtitle lists
        // (hundreds of entries to build and parse), and don't hang on a stalled socket.
        std::vector<std::string> args{"-J",
                                      "--no-playlist",
                                      "--socket-timeout", "20",
                                      "--extractor-retries", "2",
                                      "--extractor-args", "youtube:skip=translated_subs"};
        if (attempt == Impersonate) args.insert(args.end(), {"--impersonate", "chrome"});
        if (!youtube && attempt != Plain && !ctx.referrer.empty()) args.insert(args.end(), {"--referer", ctx.referrer});
        if (!youtube && attempt == AsBrowser && !ctx.userAgent.empty()) args.insert(args.end(), {"--user-agent", ctx.userAgent});
        if (!cookies.empty() && attempt != NoCookies) args.insert(args.end(), {"--cookies", cookies.string()});
        args.insert(args.end(), {"--", url});
        auto p = platform::runProcess(ytdlp, args, kTimeout, stop);
        if (p.err.find("JavaScript runtime") != std::string::npos) noJsRuntime = true;

        if (!p.started) {
            // ENOENT for a file that exists: a script whose interpreter is gone (a pipx/venv
            // install left behind by a Python upgrade).
            std::string why = p.startError.empty() ? "" : " (" + ytdlp.string() + ": " + p.startError + ")";
            last = {std::nullopt, "cannot start yt-dlp" + why + "; try reinstalling it"};
            break;
        }
        if (p.cancelled) {
            last = {std::nullopt, "cancelled"};
            break;
        }
        if (p.timedOut) {
            last = {std::nullopt, "yt-dlp took too long"};
            break;
        }
        if (p.exitCode == 0) {
            std::string error;
            auto info = parseYtdlpJson(p.out, &error);
            last = {std::move(info), error};
            break;
        }
        last = {std::nullopt, ytdlpError(p)};
        if (firstError.empty()) firstError = last.error;
        if (youtube && looksOutdated(last.error) && !updated) {
            updated = true;  // once per lookup: a newer yt-dlp often fixes it
            if (updateYtdlp(ytdlp, stop)) {
                --attempt;  // same attempt again, with the new version
                continue;
            }
        }
        if (youtube ? !looksOutdated(last.error) : !looksBlocked(last.error)) break;
    }
    if (!last.info && !firstError.empty() && (youtube || looksBlocked(last.error))) last.error = firstError;  // the most telling one
    if (!last.info && youtube && noJsRuntime)
        last.error += " (yt-dlp has no JavaScript runtime: install deno, or run `yt-dlp --js-runtimes node` once configured)";
    std::error_code ec;
    if (!cookies.empty()) fs::remove(cookies, ec);  // don't leave the session lying around
    return last;
}

// ---- playlists -------------------------------------------------------------------------------

bool isPlaylistUrl(const std::string& url) {
    if (!isYoutube(url)) return false;
    // /playlist?list=... is a list; /watch?v=...&list=... is the one video that was clicked.
    return url.find("/playlist?") != std::string::npos && url.find("list=") != std::string::npos;
}

PlaylistResult runPlaylistLookup(const fs::path& ytdlp, const std::string& url, const MediaContext& ctx, const std::stop_token& stop) {
    if (ytdlp.empty()) return {std::nullopt, "yt-dlp is not installed"};
    fs::path cookies;
    if (auto text = netscapeCookies(ctx.cookiesJson); !text.empty())
        cookies = platform::writePrivateTempFile("fdl-cookies-", ".txt", text);
    std::vector<std::string> args{"-J", "--flat-playlist", "--socket-timeout", "20", "--extractor-retries", "2"};
    if (!cookies.empty()) args.insert(args.end(), {"--cookies", cookies.string()});
    args.insert(args.end(), {"--", url});
    auto p = platform::runProcess(ytdlp, args, std::chrono::seconds(180), stop);
    PlaylistResult r;
    if (!p.started) r.error = "cannot start yt-dlp";
    else if (p.cancelled) r.error = "cancelled";
    else if (p.timedOut) r.error = "yt-dlp took too long";
    else if (p.exitCode != 0) r.error = ytdlpError(p);
    else r.info = parsePlaylistJson(p.out, &r.error);
    std::error_code ec;
    if (!cookies.empty()) fs::remove(cookies, ec);
    return r;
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

#pragma once
// Turning a video page into its formats: `yt-dlp -J`, run as a job on the engine's probe
// threads (a lookup takes 2-3 s: ~0.5 s for yt-dlp to start, the rest extraction and network).
//
// Results are cached for 20 minutes and concurrent requests for the same URL share one run,
// so a prefetch (started when the browser sees a video), the format menu and the download
// that follows cost one lookup. Prefetches run at background priority: only when no lookup
// someone is waiting for is queued.
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#include "fdl/media/Media.hpp"

namespace fdl {

class WorkerPool;

// The browser session a page was opened in; many sites only answer with it.
struct MediaContext {
    std::string referrer;
    std::string userAgent;
    std::string cookiesJson;  // see netscapeCookies()
};

struct MediaLookupResult {
    std::optional<MediaInfo> info;
    std::string error;  // when there is no info
};

// One blocking `yt-dlp -J` run (no cache); stops soon after `stop` is requested.
MediaLookupResult runMediaLookup(const std::filesystem::path& ytdlp, const std::string& url, const MediaContext& ctx,
                                 const std::stop_token& stop = {});

// A YouTube playlist page (not a video that happens to carry a list= parameter).
bool isPlaylistUrl(const std::string& url);

struct PlaylistResult {
    std::optional<PlaylistInfo> info;
    std::string error;  // when there is no info
};
// `yt-dlp --flat-playlist -J`: the entries' ids, titles and addresses, without resolving any of them.
PlaylistResult runPlaylistLookup(const std::filesystem::path& ytdlp, const std::string& url, const MediaContext& ctx,
                                 const std::stop_token& stop = {});

// yt-dlp in PATH or the usual per-user places; empty if not installed.
std::filesystem::path findYtdlp();

class MediaLookups {
public:
    using Callback = std::function<void(const MediaLookupResult&)>;

    // `ytdlp`: the program to run; empty = findYtdlp() at each lookup (so installing it
    // later works without a restart).
    explicit MediaLookups(WorkerPool& pool, std::filesystem::path ytdlp = {});

    // `done` runs on a probe thread - or right away on the caller's thread if cached.
    // `fresh`: ignore the cache (the stream links expired).
    void lookup(const std::string& url, const MediaContext& ctx, bool fresh, Callback done);
    // A guess that someone will look `url` up soon: background priority, no callback.
    void prefetch(const std::string& url, const MediaContext& ctx);

    int runs() const;  // yt-dlp runs so far (tests, diagnostics)

private:
    using Clock = std::chrono::steady_clock;
    struct Pending {
        std::vector<Callback> callbacks;
        MediaContext ctx;
        bool running = false;
        Clock::time_point queuedAt;
    };
    void submit(const std::string& url, bool background);
    void run(const std::string& url, const std::stop_token& stop);

    WorkerPool& pool_;
    std::filesystem::path ytdlp_;
    mutable std::mutex m_;
    std::map<std::string, std::pair<Clock::time_point, MediaInfo>> cache_;
    std::map<std::string, Pending> pending_;
    int runs_ = 0;
};

}  // namespace fdl

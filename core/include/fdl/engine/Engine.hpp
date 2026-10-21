#pragma once
// The download engine (docs/ENGINE.md). It owns a fixed set of threads, by role:
//   network (1)  every download's HTTP traffic and state (libcurl multi handle)
//   probe   (4)  blocking look-ups: HTTP probes, HLS playlists and keys, yt-dlp lookups
//   post    (2)  checksum verification, archive extraction
//   disk    (4)  all file writes, in order per download (IoQueue)
// All public methods are thread-safe and never block on network or disk.
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "fdl/media/MediaLookup.hpp"
#include "fdl/model/Download.hpp"
#include "fdl/model/Settings.hpp"

namespace fdl {

class EngineCore;

class Engine {
public:
    using EventFn = std::function<void(const DownloadInfo&)>;

    explicit Engine(Settings settings = Settings::defaults());
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Called on the network thread on every state change and ~4x per second for active
    // downloads; must be quick (copy and hand over to your own thread).
    void onEvent(EventFn fn);

    DownloadId add(DownloadRequest req);
    void pause(DownloadId id);
    void resume(DownloadId id);
    // Removes the download from the engine; optionally deletes partial/complete files.
    void remove(DownloadId id, bool deleteFiles = false);

    void setSettings(const Settings& s);
    void setSpeedLimit(std::int64_t bytesPerSecond);

    std::vector<DownloadInfo> snapshot() const;

    // The formats a video page offers (yt-dlp, on the probe threads; cached for 20 min).
    // `done` runs on a probe thread, or right away if cached. `fresh`: ignore the cache.
    void lookupMedia(const std::string& url, const MediaContext& ctx, bool fresh, MediaLookups::Callback done);
    // The same, ahead of time and at background priority: a video was seen on a page.
    void prefetchMedia(const std::string& url, const MediaContext& ctx);

    // Pauses everything, flushes resume data, stops all threads (called by the destructor too).
    void shutdown();

private:
    std::unique_ptr<EngineCore> d;
};

}  // namespace fdl

#pragma once
#include <QString>

#include <filesystem>
#include <vector>

#include "fdl/service/media/ExternalJob.hpp"
#include "fdl/engine/Engine.hpp"
#include "fdl/media/Media.hpp"
#include "fdl/util/RateEstimator.hpp"

class QProcess;

namespace fdl {

class MediaResolver;
class YtdlpJob;

// A video page (YouTube etc.) downloaded by fdl itself:
//   1. yt-dlp resolves the page into stream URLs (MediaResolver),
//   2. the engine downloads the chosen video and audio streams in parallel, each with
//      segmented/adaptive connections or as HLS fragments (hidden "part" downloads),
//   3. ffmpeg merges them (stream copy) or converts the audio (MP3/M4A).
// Expired stream URLs (HTTP 403) are re-resolved and the parts resume where they were.
// Formats fdl can't fetch itself (DASH etc.) fall back to a plain yt-dlp download.
class MediaJob : public ExternalJob {
    Q_OBJECT
public:
    // Engine ids of the hidden part downloads: kPartBase + parent * kMaxParts + index.
    static constexpr DownloadId kPartBase = DownloadId(1) << 40;
    static constexpr int kMaxParts = 16;  // video, audio, subtitles
    static DownloadId partId(DownloadId parent, int k) { return kPartBase + parent * kMaxParts + k; }
    static bool isPartId(DownloadId id) { return id >= kPartBase; }
    static DownloadId parentOf(DownloadId id) { return (id - kPartBase) / kMaxParts; }

    // Where a new job for `req` would put its file (before avoiding name clashes); empty if
    // fdl can't fetch the chosen streams itself. Two requests with the same planned path
    // are the same download (they'd share their part files).
    static std::filesystem::path plannedPath(const MediaInfo& info, const DownloadRequest& req, const Settings& settings);

    // req.handlerData: {"format": "<option id>", "title": "...", "audio": "<language>",
    //                   "subs": ["<language>", ...], "subFormat": "vtt" | "srt"}.
    MediaJob(DownloadRequest req, Engine& engine, MediaResolver& resolver, const Settings& settings,
             QObject* parent = nullptr);
    ~MediaJob() override;

    void start() override;
    void stop() override;
    bool running() const override;
    void remove(bool deleteFiles) override;

    void onPartEvent(const DownloadInfo& info);

private:
    enum class Phase { Idle, Resolving, Downloading, PostProcessing, Done, Failed, Fallback };
    struct Part {
        DownloadId id = 0;
        MediaFormat fmt;
        std::filesystem::path path;
        DownloadInfo info;
        bool added = false;  // known to the engine in this session
        bool done = false;
        bool sub = false;    // subtitle: saved next to the video as is (after the media parts)
        std::filesystem::path srt;  // subtitle wanted as SRT: converted from `path` (VTT) to this
    };

    void resolve(bool fresh, bool fromPage = false);
    void onResolved(const std::optional<MediaInfo>& info, const QString& error);
    void addParts();
    bool allPartsDone() const;
    void startPostProcess();
    void onFfmpegFinished(int exitCode);
    void fail(const QString& error);
    void finishSubtitle(Part& p);
    void publish();
    std::int64_t partSize(const Part& p) const;
    int connectionsFor(const Part& p) const;

    DownloadRequest req_;
    Engine& engine_;
    MediaResolver& resolver_;
    const Settings& settings_;
    std::string option_, title_;
    std::string audio_;              // audio language, "" = system language / best
    std::vector<std::string> subs_;  // subtitle languages to save
    bool subsAsSrt_ = false;
    std::string cookiesJson_;  // browser cookies from the extension (for yt-dlp)
    std::string pageUrl_;      // the page the video was found on: where fresh links come from when these expire
    bool triedPage_ = false;   // this round of refreshing already went through the page
    std::int64_t refreshedAt_ = 0;  // bytes received when links were last refreshed (progress resets the cap)

    RateEstimator rate_;  // the speed and time left shown
    Phase phase_ = Phase::Idle;
    bool paused_ = true;  // user intent
    bool refreshing_ = false;
    std::string refreshCause_;  // the part error that made us fetch fresh stream URLs
    int refreshes_ = 0;
    MediaInfo media_;
    MediaSelection sel_;
    bool haveSelection_ = false;
    std::vector<Part> parts_;
    std::filesystem::path final_, temp_;

    QProcess* ffmpeg_ = nullptr;
    bool ffmpegStopping_ = false;
    std::int64_t ffmpegDoneUs_ = 0;
    QString ffmpegError_;

    YtdlpJob* fallback_ = nullptr;
    std::string error_;
};

}  // namespace fdl

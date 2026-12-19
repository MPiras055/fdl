#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "fdl/model/Segment.hpp"

namespace fdl {

using DownloadId = std::int64_t;

// Extracting comes last so stored state names/values of older entries stay valid.
enum class State { Queued, Probing, Downloading, Paused, Completed, Failed, Extracting };
const char* toString(State s);
State stateFromString(const std::string& s);

struct DownloadRequest {
    DownloadId id = 0;            // 0 = let the engine assign one
    std::string url;
    std::string dir;              // empty = settings (category folder / download dir)
    std::string fileName;         // empty = from Content-Disposition / URL
    std::string referrer;
    std::string cookies;          // "a=b; c=d"
    std::string userAgent;        // empty = settings
    std::vector<std::string> headers;  // "Name: value"
    std::string username, password;
    std::string proxy;            // empty = settings
    int connections = 0;          // 0 = settings
    bool startPaused = false;
    std::string handler;          // "" = fdl engine; GUI-only: "ytdlp" (yt-dlp downloads the page),
                                  // "media" (yt-dlp resolves streams, fdl downloads + merges them)
    std::string handlerData;      // handler-specific JSON (e.g. chosen format)
    // Resume data normally only matches the same URL. Media stream URLs expire and change,
    // so they resume by this key instead (same key + same size = same content).
    std::string resumeKey;
    std::int64_t maxRequestSize = 0;  // >0: each HTTP request asks for at most this many bytes
    std::string protocol;         // "" = plain file, "hls" = `url` is an HLS (.m3u8) playlist
    std::int64_t expectedSize = -1;  // HLS: size estimate (bitrate x duration) until fragments tell
    std::string checksum;         // verify when done: "sha256:<hex>" or bare hex (see parseChecksum)
};

void to_json(nlohmann::json& j, const DownloadRequest& r);
void from_json(const nlohmann::json& j, DownloadRequest& r);

// Live state of the connection working on segments[i].
struct ConnInfo {
    bool active = false;
    double speed = 0;             // bytes/s
    int retries = 0;
};

// Progress of unpacking a finished archive.
struct ExtractInfo {
    bool active = false;          // extraction ran or is running for this download
    std::string phase;            // "" = archive extraction, else e.g. "Merging", "Converting to MP3"
    std::int64_t done = 0, total = -1;  // bytes (uncompressed when known, else compressed read)
    int filesDone = 0, filesTotal = -1;
    int threads = 1;
    double speed = 0;
    std::string current;          // entry being written
    std::string destDir;
    std::string error;
};

// Snapshot of a download, delivered with every engine event.
struct DownloadInfo {
    DownloadId id = 0;
    std::string url;
    std::string path;             // final path, empty until known
    std::string fileName;
    State state = State::Queued;
    std::string error;
    bool restartable = false;     // failed: only a fresh start can fix it (the person confirms first)
    bool dead = false;            // failed for good here (e.g. expired links): no retry
    std::string note;             // non-fatal hint shown next to the status (e.g. why it's slow)
    std::int64_t size = -1;
    std::int64_t downloaded = 0;
    double speed = 0;             // bytes/s, smoothed
    double eta = -1;              // seconds, -1 = unknown
    bool resumable = false;
    int activeConnections = 0;
    int targetConnections = 0;    // what the adaptive controller currently allows
    int maxConnections = 0;
    // Where the time goes (summed over the download's requests; see TransferStats).
    std::int64_t wireBytes = 0;   // received from the network, including what was thrown away
    int requests = 0, failedRequests = 0, newConnections = 0;
    double avgWaitMs = 0;         // average time from request to first byte
    std::vector<Segment> segments;
    std::vector<ConnInfo> conns;  // parallel to segments
    ExtractInfo extract;
};

}  // namespace fdl

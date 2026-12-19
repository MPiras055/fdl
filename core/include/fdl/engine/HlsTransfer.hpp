#pragma once
// An HLS playlist (.m3u8): its fragments fetched in parallel and joined in playlist order
// into one file (docs/ENGINE.md §13):
//  * the playlist and its AES keys are loaded on a background thread (fetchHls);
//  * a fragment's body is collected in memory, decrypted, then queued: appended to .part
//    if every fragment before it is there, else parked in <name>.fdlfrags/<index> until then;
//  * the sidecar records how many fragments/bytes are appended, so a resume cuts off a
//    half-appended fragment instead of appending it twice;
//  * a fragment that can't be fetched fails the download - it is never skipped (a gap
//    would desync audio and video).
#include <optional>
#include <unordered_map>
#include <string>
#include <vector>

#include "fdl/engine/SlowWatch.hpp"
#include "fdl/engine/Transfer.hpp"
#include "fdl/net/Hls.hpp"

namespace fdl {

class HlsTransfer final : public TransferBase {
public:
    using TransferBase::TransferBase;
    ~HlsTransfer();

    void begin();
    void onPlaylist(std::optional<HlsStream> stream, const std::string& error);  // on the network thread
    void fill();
    std::size_t onData(Request& r, const char* data, std::size_t len);
    void onDone(Request& r, CURLcode rc);
    void sample(Clock::time_point now);  // HlsSplit.cpp: spots slow connections
    void resetMeters() {}
    void clearRetries();
    void stop();
    void forget();
    std::int64_t downloaded() const;
    int activeRequests() const { return static_cast<int>(active_.size()); }
    bool resumable() const { return true; }
    void describe(DownloadInfo& info) const;
    nlohmann::json resumeRecord() const;
    void resumeRecordQueued();
    std::int64_t finalSize() const { return appendedBytes_; }
    std::filesystem::path scratchDir() const { return fragDir_; }

private:
    void prepare(HlsStream stream);
    bool loadResume();
    void store(std::size_t k, std::string&& body);
    void appendParked();
    std::filesystem::path fragPath(std::size_t k) const { return fragDir_ / std::to_string(k); }
    double weight(std::size_t k) const;  // the entry's share of the progress (its duration)
    void markFetched(std::size_t k, std::int64_t bytes);
    void releaseRequest(Request& r);
    void retryFragment(std::size_t k, CURLcode rc, long httpCode, const std::string& err);

    // ---- fragments fetched in pieces (HlsSplit.cpp) ----------------------------------------
    // Two situations leave a fragment on one slow connection: the tail of the download (few
    // fragments left, connections idle) and a connection that is slow or has decayed (many
    // servers cap each connection, some only after a burst). Then the unfinished part of a
    // fragment is cut in two, the second half asked for by a helper request with a Range header
    // (on a fresh connection when the old one was slow), repeatedly if need be. The pieces are
    // joined in memory (before decrypting). A server that ignores ranges is noticed, and splitting
    // stops for the whole download; a failing piece just sends its fragment back to be fetched whole.
    struct Part {
        std::int64_t start = 0, end = 0;  // body bytes [start, end)
        Request* req = nullptr;           // nullptr once done
        std::string body;
        bool done = false;
    };
    struct Assembly {
        std::int64_t total = 0;
        std::vector<Part> parts;          // in order, tiling [0, total)
    };
    void trySplit(int active, int limit);
    bool splitRequest(Request* r, bool recycle);
    void onPartDone(Request& r, CURLcode rc);
    void abandonAssembly(std::size_t k);
    std::int64_t remainingOf(const Request& r) const;  // bytes this request still has to receive, -1 = unknown
    std::unordered_map<std::size_t, Assembly> asm_;
    std::vector<bool> noSplit_;      // fragments not to split again (something went wrong with them)
    std::vector<std::uint8_t> recycles_;  // times a fragment's slow connection was replaced
    SlowWatch slow_;                 // finds connections worth replacing
    int replaced_ = 0;               // slow connections replaced so far
    bool noRanges_ = false;          // the server ignores Range: never split
    Clock::time_point noSplitUntil_{};

    HlsStream stream_;
    std::filesystem::path fragDir_;
    // per playlist entry:
    std::vector<std::int64_t> size_;     // bytes once fetched, -1 = not yet (meaningful from appended_ on)
    std::vector<Request*> reqs_;         // nullptr when idle
    std::vector<int> retries_;
    std::vector<Clock::time_point> retryAt_;
    std::vector<Request*> active_;       // the requests in flight (few; reqs_ has one slot per entry)
    std::size_t appended_ = 0;           // entries [0, appended_) are in .part
    std::size_t cursor_ = 0;             // entries [appended_, cursor_) are all fetched or in flight
    std::int64_t appendedBytes_ = 0;
    // Running totals, so progress doesn't walk the whole playlist on every tick:
    std::int64_t parkedBytes_ = 0;       // fetched, not yet appended
    double mediaDuration_ = 0;           // seconds, 0 = the playlist gives none
    double fetchedWeight_ = 0;           // duration (or count) of the entries fetched so far
    double totalWeight_ = 0;
    std::vector<std::filesystem::path> appendedFiles_;  // parked files appended: deleted after the next sidecar
};

}  // namespace fdl

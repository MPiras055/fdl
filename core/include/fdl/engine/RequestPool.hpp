#pragma once
// The HTTP side of the engine: one libcurl multi handle running every request of every
// download on the engine thread (see docs/ENGINE.md §6 for how libcurl works).
//
// A Request is one HTTP request in flight - a segment's byte range, an HLS fragment. Its
// task's transfer receives the data (onData) and the outcome (onDone). The pool keeps
// finished easy handles for reuse, enforces the speed limit before data reaches a transfer,
// and remembers requests paused for tokens or for the disk.
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <curl/curl.h>

namespace fdl {

class Limiter;
class RequestPool;
struct Task;

struct Request {
    Task* task = nullptr;         // whose request: task->transfer gets the data
    RequestPool* pool = nullptr;
    std::size_t slot = 0;         // the transfer's index: segment, playlist entry
    CURL* handle = nullptr;
    curl_slist* headers = nullptr;
    bool statusChecked = false;   // the owner looked at the status of the first data
    bool rangeRejected = false;   // ... and found the server ignored the byte range
    bool statsCollected = false;
    std::int64_t requestEnd = -1; // last byte asked for, -1 = to the end
    std::int64_t contentLength = -1;  // what the server announced for the body, -1 = unknown
    std::string body;             // for owners that collect whole bodies (HLS fragments)
    // HLS fragments fetched in pieces (see HlsTransfer): a piece's request carries where it starts in
    // the fragment, and the first piece stops itself at bodyLimit bytes (limitReached).
    bool inSplit = false;
    std::int64_t partStart = 0;
    std::int64_t bodyLimit = -1;
    bool limitReached = false;
    // How fast this request is going now (smoothed over the last seconds), for spotting stragglers.
    std::chrono::steady_clock::time_point startedAt{}, sampledAt{};
    std::int64_t sampledBytes = 0;
    double rate = 0;              // smoothed
    double lastInst = 0;          // over the last half second
    int slowStreak = 0;           // consecutive half-second windows far below what a fresh connection does
    bool rateKnown = false;
    char error[CURL_ERROR_SIZE] = {};

    long responseCode() const;
    std::string errorText(CURLcode rc) const;  // libcurl's detailed message, else the code's

private:
    friend class RequestPool;
    bool waitingForTokens = false;
    bool waitingForDisk = false;
};

class RequestPool {
public:
    explicit RequestPool(Limiter& limiter);
    ~RequestPool();  // all requests must be released by then
    RequestPool(const RequestPool&) = delete;
    RequestPool& operator=(const RequestPool&) = delete;

    CURLM* multi() const { return multi_; }

    // A request for `url` with the download's headers, cookies, auth and proxy; not started.
    Request* create(Task& task, std::size_t slot, const std::string& url, const std::string& userAgent,
                    const std::string& proxy);
    void wakeup();  // from any thread: interrupts poll()
    void setRange(Request& r, std::int64_t from, std::int64_t to);  // to < 0: to the end
    bool start(Request* r);    // false: libcurl refused it (and it is released)
    void release(Request* r);  // stops it if running; the handle goes back to the pool

    // An owner returning CURL_WRITEFUNC_PAUSE from onData because its disk lane is full
    // calls this first; resumeWaiting() continues it once `diskHasRoom` says so.
    void pauseForDisk(Request& r);
    void resumeWaiting(bool tokensAvailable, const std::function<bool(const Request&)>& diskHasRoom);
    bool anyWaitingForTokens() const { return !waitingForTokens_.empty(); }

    void perform();                      // network I/O; onData callbacks happen in here
    void poll(int timeoutMs);            // sleep until sockets are ready, a wake-up, or the timeout
    // Each finished request: f(request, result). Its transfer releases it.
    void drainFinished(const std::function<void(Request*, CURLcode)>& f);

private:
    void collectStats(Request& r);
    static std::size_t onWrite(char* data, std::size_t size, std::size_t n, void* user);

    static constexpr std::size_t kMaxIdle = 64;
    Limiter& limiter_;
    CURLM* multi_;
    std::vector<CURL*> idle_;  // reset handles: they keep their TLS session and DNS caches
    std::vector<Request*> waitingForTokens_, waitingForDisk_;
};

}  // namespace fdl

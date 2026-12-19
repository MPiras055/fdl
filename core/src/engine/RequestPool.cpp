#include "fdl/engine/RequestPool.hpp"

#include <algorithm>

#include "fdl/engine/Limiter.hpp"
#include "fdl/engine/Task.hpp"
#include "fdl/net/Http.hpp"

namespace fdl {

long Request::responseCode() const {
    long code = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &code);
    return code;
}

std::string Request::errorText(CURLcode rc) const { return error[0] ? error : curl_easy_strerror(rc); }

RequestPool::RequestPool(Limiter& limiter) : limiter_(limiter), multi_(curl_multi_init()) {
    ensureCurlInit();
    curl_multi_setopt(multi_, CURLMOPT_MAX_HOST_CONNECTIONS, 0L);  // fdl decides how many
    // Without this, libcurl runs every request to one host as a stream of a single HTTP/2
    // connection: "8 connections" would then share one TCP connection (and one per-connection
    // throttle of the server), and parallel fragments/segments would gain almost nothing.
    curl_multi_setopt(multi_, CURLMOPT_PIPELINING, CURLPIPE_NOTHING);
}

RequestPool::~RequestPool() {
    for (CURL* h : idle_) curl_easy_cleanup(h);
    curl_multi_cleanup(multi_);
}

Request* RequestPool::create(Task& task, std::size_t slot, const std::string& url, const std::string& userAgent,
                             const std::string& proxy) {
    auto* r = new Request;
    r->task = &task;
    r->pool = this;
    r->slot = slot;
    r->startedAt = r->sampledAt = std::chrono::steady_clock::now();
    if (idle_.empty()) {
        r->handle = curl_easy_init();
    } else {
        r->handle = idle_.back();
        idle_.pop_back();
    }
    r->headers = applyCommonOptions(r->handle, task.req, userAgent, proxy);
    curl_easy_setopt(r->handle, CURLOPT_URL, url.c_str());
    curl_easy_setopt(r->handle, CURLOPT_PRIVATE, r);
    curl_easy_setopt(r->handle, CURLOPT_WRITEFUNCTION, onWrite);
    curl_easy_setopt(r->handle, CURLOPT_WRITEDATA, r);
    curl_easy_setopt(r->handle, CURLOPT_ERRORBUFFER, r->error);
    curl_easy_setopt(r->handle, CURLOPT_BUFFERSIZE, 256L * 1024);
    return r;
}

void RequestPool::setRange(Request& r, std::int64_t from, std::int64_t to) {
    r.requestEnd = to;
    auto range = std::to_string(from) + "-" + (to >= 0 ? std::to_string(to) : "");
    curl_easy_setopt(r.handle, CURLOPT_RANGE, range.c_str());  // copied by libcurl
}

bool RequestPool::start(Request* r) {
    if (curl_multi_add_handle(multi_, r->handle) == CURLM_OK) return true;
    release(r);
    return false;
}

void RequestPool::release(Request* r) {
    collectStats(*r);
    if (r->waitingForTokens) std::erase(waitingForTokens_, r);
    if (r->waitingForDisk) std::erase(waitingForDisk_, r);
    curl_multi_remove_handle(multi_, r->handle);
    if (idle_.size() < kMaxIdle) {
        curl_easy_reset(r->handle);
        idle_.push_back(r->handle);
    } else {
        curl_easy_cleanup(r->handle);
    }
    curl_slist_free_all(r->headers);
    delete r;
}

// Adds what the request did to its download's counters, before its handle is recycled.
void RequestPool::collectStats(Request& r) {
    if (!r.task || r.statsCollected) return;
    r.statsCollected = true;
    curl_off_t bytes = 0, pre = 0, start = 0;
    long connects = 0;
    curl_easy_getinfo(r.handle, CURLINFO_SIZE_DOWNLOAD_T, &bytes);
    curl_easy_getinfo(r.handle, CURLINFO_PRETRANSFER_TIME_T, &pre);
    curl_easy_getinfo(r.handle, CURLINFO_STARTTRANSFER_TIME_T, &start);
    curl_easy_getinfo(r.handle, CURLINFO_NUM_CONNECTS, &connects);
    auto& st = r.task->stats;
    st.wireBytes += bytes;
    ++st.requests;
    st.newConnections += static_cast<int>(connects);
    if (start > pre && pre > 0) st.waitSeconds += static_cast<double>(start - pre) / 1e6;
}

void RequestPool::pauseForDisk(Request& r) {
    r.waitingForDisk = true;
    waitingForDisk_.push_back(&r);
}

void RequestPool::resumeWaiting(bool tokensAvailable, const std::function<bool(const Request&)>& diskHasRoom) {
    std::vector<Request*> go;
    if (tokensAvailable && !waitingForTokens_.empty()) {
        go = std::move(waitingForTokens_);
        waitingForTokens_.clear();
        for (Request* r : go) r->waitingForTokens = false;
    }
    std::erase_if(waitingForDisk_, [&](Request* r) {
        if (!diskHasRoom(*r)) return false;
        r->waitingForDisk = false;
        go.push_back(r);
        return true;
    });
    // libcurl delivers the held-back data from inside this call, so a request may pause
    // again right away (it then re-enters one of the lists).
    for (Request* r : go) curl_easy_pause(r->handle, CURLPAUSE_CONT);
}

void RequestPool::perform() {
    int running = 0;
    curl_multi_perform(multi_, &running);
}

void RequestPool::wakeup() { curl_multi_wakeup(multi_); }

void RequestPool::poll(int timeoutMs) { curl_multi_poll(multi_, nullptr, 0, timeoutMs, nullptr); }

void RequestPool::drainFinished(const std::function<void(Request*, CURLcode)>& f) {
    int left = 0;
    while (CURLMsg* m = curl_multi_info_read(multi_, &left)) {
        if (m->msg != CURLMSG_DONE) continue;
        Request* r = nullptr;
        curl_easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, reinterpret_cast<char**>(&r));
        if (m->data.result != CURLE_OK && r->task) ++r->task->stats.failed;
        f(r, m->data.result);
    }
}

// libcurl's write callback, on the network thread inside perform(): the speed limit first,
// then the transfer. Return values: see docs/ENGINE.md §6 ("The write callback contract").
std::size_t RequestPool::onWrite(char* data, std::size_t size, std::size_t n, void* user) {
    auto* r = static_cast<Request*>(user);
    RequestPool& pool = *r->pool;
    if (!pool.limiter_.hasTokens()) {
        r->waitingForTokens = true;
        pool.waitingForTokens_.push_back(r);
        return CURL_WRITEFUNC_PAUSE;  // libcurl re-delivers this data after CURLPAUSE_CONT
    }
    std::size_t len = size * n;
    std::size_t taken = r->task->visit([&](auto& t) { return t.onData(*r, data, len); });
    if (taken != CURL_WRITEFUNC_PAUSE) pool.limiter_.consume(len);
    return taken;
}

}  // namespace fdl

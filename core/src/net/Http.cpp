#include "fdl/net/Http.hpp"

#include <condition_variable>
#include <mutex>

namespace fdl {

void ensureCurlInit() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

curl_slist* applyCommonOptions(CURL* h, const DownloadRequest& req, const std::string& userAgent,
                               const std::string& proxy) {
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 20L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 20L);
    // Abort connections that stall (< 1 byte/s for 60 s); the engine retries them.
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 30L);  // a stalled connection is noticed after 30 s, not a minute
    curl_easy_setopt(h, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, nullptr);  // byte ranges must address raw bytes
    curl_easy_setopt(h, CURLOPT_TCP_KEEPALIVE, 1L);
    const auto& ua = req.userAgent.empty() ? userAgent : req.userAgent;
    if (!ua.empty()) curl_easy_setopt(h, CURLOPT_USERAGENT, ua.c_str());
    const auto& px = req.proxy.empty() ? proxy : req.proxy;
    if (!px.empty()) curl_easy_setopt(h, CURLOPT_PROXY, px.c_str());
    if (!req.referrer.empty()) curl_easy_setopt(h, CURLOPT_REFERER, req.referrer.c_str());
    if (!req.cookies.empty()) curl_easy_setopt(h, CURLOPT_COOKIE, req.cookies.c_str());
    if (!req.username.empty()) {
        curl_easy_setopt(h, CURLOPT_USERNAME, req.username.c_str());
        curl_easy_setopt(h, CURLOPT_PASSWORD, req.password.c_str());
        curl_easy_setopt(h, CURLOPT_HTTPAUTH, CURLAUTH_ANY);
        curl_easy_setopt(h, CURLOPT_UNRESTRICTED_AUTH, 0L);
    }
    curl_slist* list = nullptr;
    for (const auto& hdr : req.headers) list = curl_slist_append(list, hdr.c_str());
    if (list) curl_easy_setopt(h, CURLOPT_HTTPHEADER, list);
    return list;
}

namespace {
int onProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<const std::stop_token*>(user)->stop_requested() ? 1 : 0;
}
}  // namespace

void abortOnStop(CURL* h, const std::stop_token* stop) {
    if (!stop || !stop->stop_possible()) return;
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, stop);
}

bool sleepUnlessStopped(std::chrono::milliseconds d, const std::stop_token& stop) {
    std::mutex m;
    std::condition_variable_any cv;
    std::unique_lock lk(m);
    return !cv.wait_for(lk, stop, d, [] { return false; }) && !stop.stop_requested();
}

}  // namespace fdl

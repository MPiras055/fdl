#pragma once
#include <curl/curl.h>

#include <chrono>

#include <stop_token>
#include <string>

#include "fdl/model/Download.hpp"

namespace fdl {

// Applies redirects, timeouts, proxy, auth, cookies, referrer and user agent.
// Returns the header list the caller must free with curl_slist_free_all().
curl_slist* applyCommonOptions(CURL* h, const DownloadRequest& req, const std::string& userAgent,
                               const std::string& proxy);

// Process-wide curl_global_init (thread-safe, idempotent).
void ensureCurlInit();

// Makes a blocking transfer on `h` abort (CURLE_ABORTED_BY_CALLBACK) once `stop` is
// requested; libcurl checks at least once a second, also while connecting. `stop` must
// outlive the transfer.
void abortOnStop(CURL* h, const std::stop_token* stop);

// Sleeps for `d` unless `stop` is requested first; false if it was.
bool sleepUnlessStopped(std::chrono::milliseconds d, const std::stop_token& stop);

}  // namespace fdl

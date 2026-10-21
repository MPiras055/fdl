#pragma once
// What a failed request means and what to do about it - the same for every kind of transfer.
#include <chrono>

#include <curl/curl.h>

namespace fdl {

enum class Failure {
    Fatal,     // won't fix itself by retrying (403 expired link, 404, 410): fail the download now,
               // so its owner can react (e.g. a media job fetches fresh links)
    Pushback,  // "busy, try later" (429/503, refused/reset connections): retry, and shed connections
    Transient  // anything else (timeouts, 5xx): retry
};

Failure classifyFailure(long httpCode, CURLcode rc);

// Retries before giving up: 429/503 aren't broken links - streaming CDNs answer them
// whenever the connection count brushes their limit - so they get far more patience.
int retryLimit(long httpCode);

// Wait before retry number `retries` (1, 2, ...): 2, 4, 8, 16, 30, 30, ... seconds.
std::chrono::seconds retryDelay(int retries);

}  // namespace fdl

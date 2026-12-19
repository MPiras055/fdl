#include "fdl/engine/RetryPolicy.hpp"

#include <algorithm>

namespace fdl {

namespace {
constexpr int kMaxRetries = 8;
constexpr int kMaxPushbackRetries = 32;  // ~15 min at 30 s
}  // namespace

Failure classifyFailure(long httpCode, CURLcode rc) {
    if (httpCode >= 400 && httpCode < 500 && httpCode != 408 && httpCode != 429) return Failure::Fatal;
    if (httpCode == 429 || httpCode == 503 || rc == CURLE_COULDNT_CONNECT || rc == CURLE_GOT_NOTHING ||
        rc == CURLE_RECV_ERROR || rc == CURLE_SEND_ERROR ||
        rc == CURLE_OPERATION_TIMEDOUT)  // a connection that stalls: a server that dislikes this many of them
        return Failure::Pushback;
    return Failure::Transient;
}

int retryLimit(long httpCode) { return httpCode == 429 || httpCode == 503 ? kMaxPushbackRetries : kMaxRetries; }

std::chrono::seconds retryDelay(int retries) { return std::chrono::seconds(std::min(30, 1 << std::min(retries, 5))); }

}  // namespace fdl

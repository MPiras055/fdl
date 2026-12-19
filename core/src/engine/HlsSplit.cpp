// HlsTransfer: fragments fetched in pieces (see the comment in HlsTransfer.hpp).
#include <algorithm>
#include <cmath>

#include "fdl/engine/HlsTransfer.hpp"
#include "fdl/engine/RequestPool.hpp"
#include "fdl/engine/RetryPolicy.hpp"
#include "fdl/engine/Task.hpp"
#include "fdl/engine/TaskEvents.hpp"
#include "fdl/model/Settings.hpp"

namespace fdl {
namespace {

constexpr std::int64_t kMinLeft = 256 * 1024;  // below this a new connection can't pay for itself
constexpr double kMinSeconds = 1.5;            // ... and neither if the piece ends this soon anyway

}  // namespace

std::int64_t HlsTransfer::remainingOf(const Request& r) const {
    if (r.inSplit) {
        auto it = asm_.find(r.slot);
        if (it == asm_.end()) return -1;
        for (const Part& p : it->second.parts)
            if (p.req == &r) return p.end - p.start - static_cast<std::int64_t>(r.body.size());
        return -1;
    }
    return r.contentLength > 0 ? r.contentLength - static_cast<std::int64_t>(r.body.size()) : -1;
}

// Cuts the unfinished part of r's fragment in two. `recycle`: r's connection is slow, so r is
// dropped right here (what it has received is kept) and a helper on a fresh connection takes all
// the rest; otherwise r keeps the first half of what is left (it stops itself there) and the
// helper takes the second.
bool HlsTransfer::splitRequest(Request* r, bool recycle) {
    const std::size_t k = r->slot;
    const HlsEntry& e = stream_.playlist.entries[k];
    const std::int64_t base = e.length >= 0 ? e.offset : 0;
    auto it = asm_.find(k);
    std::int64_t total = r->contentLength, pStart = 0, pEnd = total;
    if (it != asm_.end()) {
        total = it->second.total;
        pEnd = -1;
        for (const Part& p : it->second.parts)
            if (p.req == r) pStart = p.start, pEnd = p.end;
        if (pEnd < 0) return false;
    }
    if (total <= 0) return false;
    const std::int64_t got = static_cast<std::int64_t>(r->body.size());
    const std::int64_t left = pEnd - pStart - got;
    if (left <= 0) return false;
    const std::int64_t mid = pStart + got + (recycle ? 0 : left / 2);
    if (mid >= pEnd) return false;

    Request* h = pool().create(task_, k, e.url, ctx_.settings.userAgent, ctx_.settings.proxy);
    h->inSplit = true;
    h->partStart = mid;
    pool().setRange(*h, base + mid, base + pEnd - 1);
    if (recycle) curl_easy_setopt(h->handle, CURLOPT_FRESH_CONNECT, 1L);  // not the slow connection again
    if (!pool().start(h)) return false;                                   // released by start()
    active_.push_back(h);

    Assembly& a = asm_[k];
    if (a.parts.empty()) {
        a.total = total;
        a.parts.push_back({0, total, r, {}, false});
        r->inSplit = true;
        r->partStart = 0;
    }
    auto idx = static_cast<std::size_t>(std::find_if(a.parts.begin(), a.parts.end(), [&](const Part& p) { return p.req == r; }) - a.parts.begin());
    a.parts[idx].end = mid;
    if (recycle) {
        a.parts[idx].body = std::move(r->body);
        a.parts[idx].done = true;
        a.parts[idx].req = nullptr;
        if (reqs_[k] == r) reqs_[k] = nullptr;
        std::erase(active_, r);
        pool().release(r);
    } else {
        r->bodyLimit = mid - a.parts[idx].start;
    }
    a.parts.insert(a.parts.begin() + static_cast<std::ptrdiff_t>(idx) + 1, Part{mid, pEnd, h, {}, false});
    return true;
}

// Connections are free and every fragment has been started: split the piece that has the most
// time left.
void HlsTransfer::trySplit(int active, int limit) {
    if (Clock::now() < noSplitUntil_) return;
    while (active < limit) {
        Request* best = nullptr;
        double bestSeconds = kMinSeconds;
        for (Request* r : active_) {
            if (r->bodyLimit >= 0 || noSplit_[r->slot]) continue;
            const std::int64_t left = remainingOf(*r);
            if (left < kMinLeft) continue;
            const double seconds = static_cast<double>(left) / (r->rateKnown && r->rate > 1 ? r->rate : 1 << 20);
            if (seconds > bestSeconds) {
                best = r;
                bestSeconds = seconds;
            }
        }
        if (!best) return;
        if (splitRequest(best, false)) ++active;
        else noSplit_[best->slot] = true;
    }
}

// Every loop iteration while downloading: keep each request's speed up to date and replace a
// connection that has become much slower than the rest of the download's connections.
void HlsTransfer::sample(Clock::time_point now) {
    for (Request* r : active_) slow_.sample(*r, static_cast<std::int64_t>(r->body.size()), now);
    if (noRanges_ || now < noSplitUntil_ || task_.state != State::Downloading) return;
    Request* r = slow_.slowest(
        active_, now, [&](const Request& q) { return remainingOf(q); },
        [&](const Request& q) { return q.contentLength > 0 && q.bodyLimit < 0 && !noSplit_[q.slot] && recycles_[q.slot] < 2; });
    if (!r) return;
    const std::size_t k = r->slot;
    if (splitRequest(r, true)) ++recycles_[k], ++replaced_;
    else noSplit_[k] = true;
}

// A piece of a fragment ended.
void HlsTransfer::onPartDone(Request& r, CURLcode rc) {
    const std::size_t k = r.slot;
    auto it = asm_.find(k);
    if (it == asm_.end()) return releaseRequest(r);  // the fragment was abandoned meanwhile
    Assembly& a = it->second;
    Part* part = nullptr;
    for (Part& p : a.parts)
        if (p.req == &r) part = &p;
    if (!part) return releaseRequest(r);
    const bool whole = static_cast<std::int64_t>(r.body.size()) == part->end - part->start;
    if (!whole || (rc != CURLE_OK && !r.limitReached)) {
        // A piece failed (or the server answered a range with something else): the fragment goes
        // back to be fetched whole, and not split again.
        const std::string err = r.errorText(rc);
        const long httpCode = r.responseCode();
        const bool rejected = r.rangeRejected;
        part->req = nullptr;
        releaseRequest(r);
        abandonAssembly(k);
        task_.dirty = true;
        noSplit_[k] = true;
        if (rejected) noRanges_ = true;  // this server doesn't do ranges: stop trying
        if (rejected || rc == CURLE_OK) {
            retryAt_[k] = Clock::now();
            cursor_ = std::min(cursor_, k);
        } else {
            if (classifyFailure(httpCode, rc) == Failure::Pushback) noSplitUntil_ = Clock::now() + std::chrono::seconds(30);
            retryFragment(k, rc, httpCode, err);
        }
        return fill();
    }
    part->body = std::move(r.body);
    part->done = true;
    part->req = nullptr;
    releaseRequest(r);
    task_.dirty = true;
    for (const Part& p : a.parts)
        if (!p.done) return fill();  // other pieces still running

    std::string joined = std::move(a.parts.front().body);
    joined.reserve(static_cast<std::size_t>(a.total));
    for (std::size_t i = 1; i < a.parts.size(); ++i) joined += a.parts[i].body;
    asm_.erase(it);
    const HlsEntry& e = stream_.playlist.entries[k];
    if (e.key >= 0 && !aes128Decrypt(joined, stream_.keys[static_cast<std::size_t>(e.key)], e.iv))
        return ctx_.events.failed(task_, "cannot decrypt fragment " + std::to_string(k + 1) + " (wrong key?)");
    store(k, std::move(joined));
    retries_[k] = 0;
    fill();
}

// Stops the other pieces of a fragment and forgets what they had.
void HlsTransfer::abandonAssembly(std::size_t k) {
    auto it = asm_.find(k);
    if (it == asm_.end()) return;
    for (Part& p : it->second.parts)
        if (p.req) {
            if (reqs_[k] == p.req) reqs_[k] = nullptr;
            std::erase(active_, p.req);
            pool().release(p.req);
        }
    asm_.erase(it);
}

}  // namespace fdl

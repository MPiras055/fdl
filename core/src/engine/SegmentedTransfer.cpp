#include "fdl/engine/SegmentedTransfer.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

#include "fdl/engine/TaskEvents.hpp"
#include "fdl/engine/WorkerPool.hpp"
#include "fdl/engine/RequestPool.hpp"
#include "fdl/engine/ResumeStore.hpp"
#include "fdl/engine/RetryPolicy.hpp"
#include "fdl/engine/Task.hpp"
#include "fdl/model/Settings.hpp"
#include "fdl/net/Url.hpp"

namespace fs = std::filesystem;

namespace fdl {

namespace {
constexpr std::int64_t kMinSegment = std::int64_t{256} * 1024;  // never split below this
}  // namespace

SegmentedTransfer::~SegmentedTransfer() { stop(); }

// ---- starting ------------------------------------------------------------------------------

// The probe (HEAD / ranged GET) blocks for a round trip or two: it runs on a probe thread.
void SegmentedTransfer::begin() {
    ctx_.probes.submit([req = task_.req, ua = ctx_.settings.userAgent, px = ctx_.settings.proxy, id = task_.req.id,
                        gen = task_.generation, &events = ctx_.events](const std::stop_token& stop) {
        auto result = probe(req, ua, px, stop);
        // A busy server (503) or a slow answer: try again shortly instead of failing the download.
        for (int attempt = 1; !result.ok && result.transient && attempt <= 3 && !stop.stop_requested(); ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(400 * attempt));
            result = probe(req, ua, px, stop);
        }
        if (stop.stop_requested()) return;
        events.deliver(id, gen, [result = std::move(result)](Task& t) {
            std::get<SegmentedTransfer>(*t.transfer).onProbed(result);
        });
    });
}

void SegmentedTransfer::onProbed(const ProbeResult& p) {
    if (!p.ok) return ctx_.events.failed(task_, p.error);
    prepare(p);
}

bool SegmentedTransfer::loadResume(const ProbeResult& p) {
    auto j = loadResumeData(task_.paths.sidecar, task_.paths.part, task_.req);
    if (!j) return false;
    try {
        if (!p.resumable || !j->value("resumable", false)) return false;
        if (j->at("size").get<std::int64_t>() != p.size) return false;
        auto etag = j->value("etag", std::string{}), lm = j->value("lastModified", std::string{});
        if (!etag.empty() && !p.etag.empty() && etag != p.etag) return false;  // the file changed
        if (!lm.empty() && !p.lastModified.empty() && lm != p.lastModified) return false;
        std::vector<Segment> segs;
        const auto& rec = j->at("segments");
        segs.reserve(rec.size());
        for (const auto& s : rec)
            segs.push_back({s.at(0).get<std::int64_t>(), s.at(1).get<std::int64_t>(), s.at(2).get<std::int64_t>()});
        return table_.assign(std::move(segs), p.size);  // false unless they tile the file exactly
    } catch (const std::exception&) {
        return false;
    }
}

void SegmentedTransfer::prepare(const ProbeResult& p) {
    info_ = p;
    http_ = p.effectiveUrl.rfind("http", 0) == 0;
    auto name = sanitizeFileName(task_.req.fileName.empty() ? p.fileName : task_.req.fileName);
    if (name.empty()) name = "download";
    fs::path dir = downloadFolder(task_.req, ctx_.settings, name);

    task_.paths = pathsFor(dir / name);
    bool resumed = loadResume(p);
    if (!resumed) {
        task_.paths = pathsFor(pickFreePath(dir / name));
        if (p.size == 0) {  // empty file: nothing to transfer
            std::ofstream touch(task_.paths.final, std::ios::binary);  // creates it
            task_.prepared = true;
            return ctx_.events.completedEmpty(task_);
        }
        if (p.resumable && p.size > 0)
            table_.assign(splitInitial(p.size, task_.maxConns, kMinSegment), p.size);
        else
            table_.assignWhole(p.size);
    }
    // Remember the resolved name so a restart finds the sidecar again.
    task_.req.dir = task_.paths.final.parent_path().string();
    task_.req.fileName = task_.paths.final.filename().string();

    task_.freshFile(ctx_.io);
    std::string err;
    if (!task_.file->open(task_.paths.part, &err)) return ctx_.events.failed(task_, err);
    if (!resumed) {
        task_.file->resize(0);
        if (p.size > 0 && !task_.file->preallocate(p.size, &err)) {
            task_.file->close();
            std::error_code ec;
            fs::remove(task_.paths.part, ec);
            fs::remove(task_.paths.sidecar, ec);
            return ctx_.events.failed(task_, "cannot reserve " + std::to_string(p.size) + " bytes: " + err);
        }
    }
    // Room for every connection to hold a segment and one to wait beside it: splits then
    // never reallocate.
    const std::size_t room = 2 * static_cast<std::size_t>(std::max(task_.maxConns, 1)) + 2;
    table_.reserve(room);
    conns_.clear();
    conns_.reserve(room);
    conns_.resize(table_.size());
    task_.prepared = true;
    ctx_.events.prepared(task_);
}

// ---- downloading ---------------------------------------------------------------------------

void SegmentedTransfer::reindex(std::size_t from) {
    for (std::size_t k = from; k < conns_.size(); ++k)
        if (conns_[k].req) conns_[k].req->slot = k;
}

// Finished segments that sit side by side and have no request become one.
void SegmentedTransfer::compact() {
    bool merged = false;
    for (std::size_t i = 0; i + 1 < conns_.size();) {
        if (!conns_[i].req && !conns_[i + 1].req && table_.mergeNext(i)) {
            conns_.erase(conns_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            merged = true;
        } else {
            ++i;
        }
    }
    if (merged) reindex(0);
}

// Starts requests on idle segments, then splits the largest active segment for free slots.
void SegmentedTransfer::fill() {
    if (task_.state != State::Downloading) return;
    if (table_.allComplete()) return ctx_.events.transferred(task_);
    compact();
    auto now = Clock::now();
    int active = activeRequests();
    bool parallel = info_.resumable && info_.size > 0;
    int limit = parallel ? task_.allowedConnections() : 1;
    for (std::size_t i = 0; i < conns_.size() && active < limit; ++i) {
        if (conns_[i].req || table_.complete(i) || now < conns_[i].retryAt) continue;
        if (!startRequest(i)) return;
        ++active;
    }
    while (parallel && active < limit) {
        // Only segments that are being downloaded are split; idle ones get a request above.
        auto tail = table_.splitLargest(kMinSegment, [&](std::size_t i) { return conns_[i].req != nullptr; });
        if (!tail) break;
        conns_.insert(conns_.begin() + static_cast<std::ptrdiff_t>(*tail), Conn{});
        reindex(*tail + 1);
        if (!startRequest(*tail)) return;
        ++active;
        task_.dirty = true;
    }
}

bool SegmentedTransfer::startRequest(std::size_t i) {
    Request* r = pool().create(task_, i, info_.effectiveUrl, ctx_.settings.userAgent, ctx_.settings.proxy);
    if (info_.resumable) {
        std::int64_t end = table_.end(i);
        if (task_.req.maxRequestSize > 0 && end >= 0) end = std::min(end, table_.pos(i) + task_.req.maxRequestSize - 1);
        pool().setRange(*r, table_.pos(i), end);
    } else {
        table_.rewind(i);  // no ranges: always from the start
    }
    r->sampledBytes = table_.pos(i);
    if (conns_[i].fresh) {
        curl_easy_setopt(r->handle, CURLOPT_FRESH_CONNECT, 1L);  // a slow connection was dropped: not that one again
        conns_[i].fresh = false;
    }
    conns_[i].req = r;
    if (pool().start(r)) return true;
    conns_[i].req = nullptr;
    stop();
    ctx_.events.failed(task_, "cannot start transfer");
    return false;
}

std::size_t SegmentedTransfer::onData(Request& r, const char* data, std::size_t len) {
    const std::size_t i = r.slot;
    if (!r.statusChecked) {
        r.statusChecked = true;
        // A 200 to a ranged request means the body starts at byte 0, not at our offset.
        if (http_ && info_.resumable && r.responseCode() != 206 && table_.pos(i) > 0) {
            r.rangeRejected = true;
            return 0;
        }
    }
    std::size_t take = len;
    if (table_.end(i) >= 0) {
        std::int64_t avail = table_.remaining(i);
        if (avail <= 0) return 0;  // the segment was shortened by a split: stop here
        take = static_cast<std::size_t>(std::min<std::int64_t>(avail, static_cast<std::int64_t>(len)));
    }
    if (!task_.lane.write(table_.pos(i), data, take)) {  // disk lane full (slow disk)
        pool().pauseForDisk(r);
        return CURL_WRITEFUNC_PAUSE;  // re-delivered once it drained
    }
    table_.advance(i, static_cast<std::int64_t>(take));
    return take == len ? len : 0;
}

void SegmentedTransfer::onDone(Request& r, CURLcode rc) {
    std::size_t i = r.slot;
    std::string err = r.errorText(rc);
    bool rangeRejected = r.rangeRejected;
    long httpCode = r.responseCode();
    std::int64_t requestEnd = r.requestEnd;
    conns_[i].req = nullptr;
    pool().release(&r);
    task_.dirty = true;

    if (table_.end(i) < 0 && rc == CURLE_OK) {  // unknown size: EOF marks the end
        table_.closeAtPos(i);
        info_.size = table_.downloaded();
    }
    if (table_.complete(i)) {  // (also: stopped at a split)
        conns_[i].retries = 0;
        return fill();
    }
    if (rc == CURLE_OK && requestEnd >= 0 && table_.pos(i) > requestEnd) {
        conns_[i].retries = 0;
        return fill();  // a maxRequestSize chunk is done: the next request continues the segment
    }
    Failure kind = classifyFailure(httpCode, rc);
    if (kind == Failure::Fatal) return ctx_.events.failed(task_, err);
    if (rangeRejected) {
        // The server stopped honouring ranges: start over with one connection.
        stop();
        info_.resumable = false;
        table_.assignWhole(info_.size);
        conns_.clear();
        conns_.resize(1);
        return fill();
    }
    if (kind == Failure::Pushback) ++task_.ctlErrors;  // the controller sheds connections
    if (++conns_[i].retries > retryLimit(httpCode)) return ctx_.events.failed(task_, err);
    conns_[i].retryAt = Clock::now() + retryDelay(conns_[i].retries);
    if (!info_.resumable) {
        stop();
        table_.rewind(i);
    }
}

void SegmentedTransfer::sample(Clock::time_point now) {
    std::vector<Request*> running;
    for (std::size_t k = 0; k < conns_.size(); ++k) {
        conns_[k].meter.sample(table_.pos(k), now);
        if (conns_[k].req) {
            slow_.sample(*conns_[k].req, table_.pos(k), now);
            running.push_back(conns_[k].req);
        }
    }
    if (!info_.resumable || info_.size <= 0 || task_.state != State::Downloading) return;
    // A connection that has become far slower than a fresh one (a server that is fast for the
    // first megabytes only) is dropped; fill() continues its segment on a new connection.
    Request* slow = slow_.slowest(
        running, now, [&](const Request& q) { return table_.end(q.slot) >= 0 ? table_.remaining(q.slot) : -1; },
        [&](const Request& q) { return table_.end(q.slot) >= 0; });
    if (!slow) return;
    const std::size_t i = slow->slot;
    pool().release(slow);
    conns_[i].req = nullptr;
    conns_[i].fresh = true;
    conns_[i].meter.reset();
    ++replaced_;
}

void SegmentedTransfer::resetMeters() {
    for (auto& c : conns_) c.meter.reset();
}

void SegmentedTransfer::clearRetries() {
    for (auto& c : conns_) {
        c.retries = 0;
        c.retryAt = {};
    }
}

void SegmentedTransfer::stop() {
    for (auto& c : conns_) {
        if (c.req) pool().release(c.req);
        c.req = nullptr;
    }
}

void SegmentedTransfer::forget() {
    stop();
    table_.clear();
    conns_.clear();
}

// ---- reporting -----------------------------------------------------------------------------

std::int64_t SegmentedTransfer::downloaded() const { return table_.downloaded(); }

int SegmentedTransfer::activeRequests() const {
    return static_cast<int>(std::count_if(conns_.begin(), conns_.end(), [](const Conn& c) { return c.req; }));
}

void SegmentedTransfer::describe(DownloadInfo& i) const {
    i.size = task_.prepared ? info_.size : -1;
    i.downloaded = downloaded();
    bool parallel = info_.resumable && info_.size > 0;
    i.maxConnections = parallel ? task_.maxConns : 1;
    i.targetConnections = parallel ? task_.allowedConnections() : 1;
    if (replaced_ >= 3) i.note = "The server slows its connections down: fdl keeps replacing the slow ones";
    table_.snapshot(i.segments);
    i.conns.resize(conns_.size());
    for (std::size_t k = 0; k < conns_.size(); ++k) {
        const Conn& c = conns_[k];
        i.conns[k].active = c.req != nullptr;
        i.conns[k].speed = c.req && task_.state == State::Downloading ? c.meter.bytesPerSecond() : 0;
        i.conns[k].retries = c.retries;
    }
}

nlohmann::json SegmentedTransfer::resumeRecord() const {
    auto segs = nlohmann::json::array();
    std::int64_t start = 0;
    for (std::size_t k = 0; k < table_.size(); ++k) {
        segs.push_back({start, table_.end(k), table_.pos(k) - start});
        start = table_.end(k) + 1;
    }
    return {{"effectiveUrl", info_.effectiveUrl}, {"size", info_.size}, {"etag", info_.etag},
            {"lastModified", info_.lastModified}, {"resumable", true},  {"segments", segs}};
}

}  // namespace fdl

#include "fdl/engine/SegmentedTransfer.hpp"

#include <algorithm>
#include <fstream>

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
        for (const auto& s : j->at("segments")) {
            Segment seg{s.at(0).get<std::int64_t>(), s.at(1).get<std::int64_t>(), s.at(2).get<std::int64_t>()};
            if (seg.start < 0 || seg.end >= p.size || seg.downloaded < 0 || seg.downloaded > seg.length()) return false;
            segs.push_back(seg);
        }
        if (segs.empty()) return false;
        segs_ = std::move(segs);
        return true;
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
        segs_ = p.resumable && p.size > 0 ? splitInitial(p.size, task_.maxConns, kMinSegment)
                                          : std::vector<Segment>{Segment{0, p.size > 0 ? p.size - 1 : -1, 0}};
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
    reqs_.clear();
    retries_.clear();
    retryAt_.clear();
    meters_.clear();
    resizeSlots();
    task_.prepared = true;
    ctx_.events.prepared(task_);
}

// ---- downloading ---------------------------------------------------------------------------

void SegmentedTransfer::resizeSlots() {
    reqs_.resize(segs_.size(), nullptr);
    retries_.resize(segs_.size(), 0);
    retryAt_.resize(segs_.size(), Clock::time_point{});
    meters_.resize(segs_.size(), SpeedMeter(std::chrono::seconds(3)));
}

bool SegmentedTransfer::allComplete() const {
    return !segs_.empty() && std::all_of(segs_.begin(), segs_.end(), [](const Segment& s) { return s.complete(); });
}

// Starts requests on idle segments, then splits the largest active segment for free slots.
void SegmentedTransfer::fill() {
    if (task_.state != State::Downloading) return;
    if (allComplete()) return ctx_.events.transferred(task_);
    auto now = Clock::now();
    int active = activeRequests();
    bool parallel = info_.resumable && info_.size > 0;
    int limit = parallel ? task_.allowedConnections() : 1;
    for (std::size_t i = 0; i < segs_.size() && active < limit; ++i) {
        if (reqs_[i] || segs_[i].complete() || now < retryAt_[i]) continue;
        if (!startRequest(i)) return;
        ++active;
    }
    while (parallel && active < limit) {
        // Only segments that are being downloaded are split; idle ones get a request above.
        std::vector<Segment> live;
        std::vector<std::size_t> map;
        for (std::size_t i = 0; i < segs_.size(); ++i)
            if (reqs_[i]) {
                live.push_back(segs_[i]);
                map.push_back(i);
            }
        std::size_t which = 0;
        auto tail = splitLargest(live, kMinSegment, &which);
        if (!tail) break;
        segs_[map[which]].end = live[which].end;
        segs_.push_back(*tail);
        resizeSlots();
        if (!startRequest(segs_.size() - 1)) return;
        ++active;
        task_.dirty = true;
    }
}

bool SegmentedTransfer::startRequest(std::size_t i) {
    Request* r = pool().create(task_, i, info_.effectiveUrl, ctx_.settings.userAgent, ctx_.settings.proxy);
    const Segment& s = segs_[i];
    if (info_.resumable) {
        std::int64_t end = s.end;
        if (task_.req.maxRequestSize > 0 && end >= 0) end = std::min(end, s.offset() + task_.req.maxRequestSize - 1);
        pool().setRange(*r, s.offset(), end);
    } else {
        segs_[i].downloaded = 0;  // no ranges: always from the start
    }
    reqs_[i] = r;
    if (pool().start(r)) return true;
    reqs_[i] = nullptr;
    stop();
    ctx_.events.failed(task_, "cannot start transfer");
    return false;
}

std::size_t SegmentedTransfer::onData(Request& r, const char* data, std::size_t len) {
    if (!r.statusChecked) {
        r.statusChecked = true;
        // A 200 to a ranged request means the body starts at byte 0, not at our offset.
        if (http_ && info_.resumable && r.responseCode() != 206 && segs_[r.slot].offset() > 0) {
            r.rangeRejected = true;
            return 0;
        }
    }
    Segment& s = segs_[r.slot];
    std::size_t take = len;
    if (s.end >= 0) {
        std::int64_t avail = s.end - s.offset() + 1;
        if (avail <= 0) return 0;  // the segment was shortened by a split: stop here
        take = static_cast<std::size_t>(std::min<std::int64_t>(avail, static_cast<std::int64_t>(len)));
    }
    if (!task_.lane.write(s.offset(), data, take)) {  // disk lane full (slow disk)
        pool().pauseForDisk(r);
        return CURL_WRITEFUNC_PAUSE;  // re-delivered once it drained
    }
    s.downloaded += static_cast<std::int64_t>(take);
    return take == len ? len : 0;
}

void SegmentedTransfer::onDone(Request& r, CURLcode rc) {
    std::size_t i = r.slot;
    Segment& s = segs_[i];
    std::string err = r.errorText(rc);
    bool rangeRejected = r.rangeRejected;
    long httpCode = r.responseCode();
    std::int64_t requestEnd = r.requestEnd;
    reqs_[i] = nullptr;
    pool().release(&r);
    task_.dirty = true;

    if (s.end < 0 && rc == CURLE_OK) {  // unknown size: EOF marks the end
        s.end = s.offset() - 1;
        info_.size = s.downloaded;
    }
    if (s.complete()) {  // (also: stopped at a split)
        retries_[i] = 0;
        return fill();
    }
    if (rc == CURLE_OK && requestEnd >= 0 && s.offset() > requestEnd) {
        retries_[i] = 0;
        return fill();  // a maxRequestSize chunk is done: the next request continues the segment
    }
    Failure kind = classifyFailure(httpCode, rc);
    if (kind == Failure::Fatal) return ctx_.events.failed(task_, err);
    if (rangeRejected) {
        // The server stopped honouring ranges: start over with one connection.
        stop();
        info_.resumable = false;
        segs_ = {Segment{0, info_.size > 0 ? info_.size - 1 : -1, 0}};
        reqs_.assign(1, nullptr);
        retries_.assign(1, 0);
        retryAt_.assign(1, Clock::time_point{});
        meters_.clear();
        resizeSlots();
        return fill();
    }
    if (kind == Failure::Pushback) ++task_.ctlErrors;  // the controller sheds connections
    if (++retries_[i] > retryLimit(httpCode)) return ctx_.events.failed(task_, err);
    retryAt_[i] = Clock::now() + retryDelay(retries_[i]);
    if (!info_.resumable) {
        stop();
        s.downloaded = 0;
    }
}

void SegmentedTransfer::sample(Clock::time_point now) {
    for (std::size_t k = 0; k < segs_.size(); ++k) meters_[k].sample(segs_[k].downloaded, now);
}

void SegmentedTransfer::resetMeters() {
    for (auto& m : meters_) m.reset();
}

void SegmentedTransfer::clearRetries() {
    std::fill(retries_.begin(), retries_.end(), 0);
    std::fill(retryAt_.begin(), retryAt_.end(), Clock::time_point{});
}

void SegmentedTransfer::stop() {
    for (auto& r : reqs_) {
        if (r) pool().release(r);
        r = nullptr;
    }
}

void SegmentedTransfer::forget() {
    stop();
    segs_.clear();
    reqs_.clear();
    retries_.clear();
    retryAt_.clear();
    meters_.clear();
}

// ---- reporting -----------------------------------------------------------------------------

std::int64_t SegmentedTransfer::downloaded() const {
    std::int64_t n = 0;
    for (const auto& s : segs_) n += s.downloaded;
    return n;
}

int SegmentedTransfer::activeRequests() const {
    return static_cast<int>(std::count_if(reqs_.begin(), reqs_.end(), [](Request* r) { return r; }));
}

void SegmentedTransfer::describe(DownloadInfo& i) const {
    i.size = task_.prepared ? info_.size : -1;
    i.downloaded = downloaded();
    bool parallel = info_.resumable && info_.size > 0;
    i.maxConnections = parallel ? task_.maxConns : 1;
    i.targetConnections = parallel ? task_.allowedConnections() : 1;
    i.segments = segs_;
    i.conns.resize(segs_.size());
    for (std::size_t k = 0; k < segs_.size() && k < reqs_.size(); ++k) {
        i.conns[k].active = reqs_[k] != nullptr;
        i.conns[k].speed = reqs_[k] && task_.state == State::Downloading ? meters_[k].bytesPerSecond() : 0;
        i.conns[k].retries = retries_[k];
    }
}

nlohmann::json SegmentedTransfer::resumeRecord() const {
    auto segs = nlohmann::json::array();
    for (const auto& s : segs_) segs.push_back({s.start, s.end, s.downloaded});
    return {{"effectiveUrl", info_.effectiveUrl}, {"size", info_.size}, {"etag", info_.etag},
            {"lastModified", info_.lastModified}, {"resumable", true},  {"segments", segs}};
}

}  // namespace fdl

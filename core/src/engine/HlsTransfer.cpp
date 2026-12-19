#include "fdl/engine/HlsTransfer.hpp"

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

HlsTransfer::~HlsTransfer() { stop(); }

// ---- starting ------------------------------------------------------------------------------

// Loading the playlist and its keys blocks for a few requests: it runs on a probe thread.
void HlsTransfer::begin() {
    ctx_.probes.submit([req = task_.req, ua = ctx_.settings.userAgent, px = ctx_.settings.proxy, id = task_.req.id,
                        gen = task_.generation, &events = ctx_.events](const std::stop_token& stop) {
        std::string error;
        auto stream = fetchHls(req, ua, px, &error, stop);
        if (stop.stop_requested()) return;
        events.deliver(id, gen, [stream = std::move(stream), error](Task& t) mutable {
            std::get<HlsTransfer>(*t.transfer).onPlaylist(std::move(stream), error);
        });
    });
}

void HlsTransfer::onPlaylist(std::optional<HlsStream> stream, const std::string& error) {
    if (!stream) return ctx_.events.failed(task_, error);
    prepare(std::move(*stream));
}

double HlsTransfer::weight(std::size_t k) const {
    return mediaDuration_ > 0 ? stream_.playlist.entries[k].duration : 1.0;
}

bool HlsTransfer::loadResume() {
    auto j = loadResumeData(task_.paths.sidecar, task_.paths.part, task_.req);
    if (!j) return false;
    try {
        if (!j->value("hls", false)) return false;
        if (j->at("entries").get<std::size_t>() != size_.size()) return false;  // a different stream
        auto appended = j->at("appended").get<std::size_t>();
        auto bytes = j->at("bytes").get<std::int64_t>();
        std::error_code ec;
        auto have = fs::file_size(task_.paths.part, ec);
        if (ec || appended > size_.size() || bytes < 0 || static_cast<std::int64_t>(have) < bytes) return false;
        appended_ = appended;
        appendedBytes_ = bytes;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

void HlsTransfer::prepare(HlsStream stream) {
    stream_ = std::move(stream);
    const auto& entries = stream_.playlist.entries;
    const std::size_t n = entries.size();
    size_.assign(n, -1);
    appended_ = cursor_ = 0;
    appendedBytes_ = parkedBytes_ = 0;
    mediaDuration_ = stream_.playlist.duration();  // once: it sums all entries
    totalWeight_ = mediaDuration_ > 0 ? mediaDuration_ : static_cast<double>(n);

    std::string name = task_.req.fileName;
    if (name.empty()) {  // "prog_index.m3u8" -> "prog_index.ts" (".mp4" for fragmented MP4)
        auto stem = fs::path(fileNameFromUrl(task_.req.url)).stem().string();
        name = (stem.empty() ? "video" : stem) + (entries.front().duration == 0 ? ".mp4" : ".ts");
    }
    name = sanitizeFileName(name);
    if (name.empty()) name = "video.ts";
    fs::path dir = downloadFolder(task_.req, ctx_.settings, name);

    auto setPaths = [&](const fs::path& final) {
        task_.paths = pathsFor(final);
        fragDir_ = final;
        fragDir_ += ".fdlfrags";
    };
    setPaths(dir / name);
    bool resumed = loadResume();
    std::error_code ec;
    if (!resumed) {
        setPaths(pickFreePath(dir / name));
        fs::remove_all(fragDir_, ec);  // parked fragments of some other stream
    }
    task_.req.dir = task_.paths.final.parent_path().string();
    task_.req.fileName = task_.paths.final.filename().string();

    task_.freshFile(ctx_.io);
    std::string err;
    if (!task_.file->open(task_.paths.part, &err)) return ctx_.events.failed(task_, err);
    if (!task_.file->resize(appendedBytes_)) return ctx_.events.failed(task_, "cannot truncate the partial file");
    fs::create_directories(fragDir_, ec);
    if (ec) return ctx_.events.failed(task_, "cannot create " + fragDir_.string() + ": " + ec.message());

    fetchedWeight_ = 0;
    for (std::size_t k = 0; k < appended_; ++k) fetchedWeight_ += weight(k);
    for (std::size_t k = appended_; resumed && k < n; ++k) {  // fragments parked in an earlier session
        auto sz = fs::file_size(fragPath(k), ec);
        if (!ec) markFetched(k, static_cast<std::int64_t>(sz));
    }
    reqs_.assign(n, nullptr);
    noSplit_.assign(n, false);
    recycles_.assign(n, 0);
    asm_.clear();
    noRanges_ = false;
    retries_.assign(n, 0);
    retryAt_.assign(n, Clock::time_point{});
    active_.clear();
    task_.prepared = true;
    appendParked();
    ctx_.events.prepared(task_);  // writes the first sidecar: it marks the download as fdl's (see MediaJob)
}

// ---- downloading ---------------------------------------------------------------------------

void HlsTransfer::fill() {
    if (task_.state != State::Downloading) return;
    if (appended_ == size_.size()) return ctx_.events.transferred(task_);
    // Fragments are kept whole in memory until queued, so a full disk lane (slow disk)
    // means: start no more until it drains (the next tick looks again).
    if (!task_.lane.hasRoom()) return;
    auto now = Clock::now();
    int active = activeRequests();
    int limit = task_.allowedConnections();
    // cursor_ skips what is done or in flight, so a long playlist isn't rescanned on every tick.
    cursor_ = std::max(cursor_, appended_);
    bool contiguous = true, unstarted = false;
    for (std::size_t k = cursor_; k < size_.size() && active < limit; ++k) {
        if (reqs_[k] || size_[k] >= 0 || (!asm_.empty() && asm_.count(k))) {
            if (contiguous) cursor_ = k + 1;
            continue;
        }
        contiguous = false;
        if (now < retryAt_[k]) {
            unstarted = true;
            continue;
        }
        const HlsEntry& e = stream_.playlist.entries[k];
        Request* r = pool().create(task_, k, e.url, ctx_.settings.userAgent, ctx_.settings.proxy);
        if (e.length >= 0) pool().setRange(*r, e.offset, e.offset + e.length - 1);
        reqs_[k] = r;
        if (!pool().start(r)) {
            reqs_[k] = nullptr;
            stop();
            return ctx_.events.failed(task_, "cannot start transfer");
        }
        active_.push_back(r);
        ++active;
    }
    if (active < limit && !unstarted && !noRanges_) trySplit(active, limit);
}

std::size_t HlsTransfer::onData(Request& r, const char* data, std::size_t len) {
    if (!r.statusChecked) {
        r.statusChecked = true;
        // A byte-range entry answered with the whole resource (could be the entire video); or a
        // helper's range ignored.
        if (((r.inSplit && r.partStart > 0) || stream_.playlist.entries[r.slot].length >= 0) && r.responseCode() == 200) {
            r.rangeRejected = true;
            return 0;
        }
    }
    if (r.body.empty()) {  // size the buffer once: growing a 4 MiB fragment by doubling copies it ~3 times
        curl_off_t total = -1;
        curl_easy_getinfo(r.handle, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &total);
        if (total > 0) r.contentLength = static_cast<std::int64_t>(total);
        if (total > 0 && total <= (64 << 20)) r.body.reserve(static_cast<std::size_t>(total));
    }
    r.body.append(data, len);
    if (r.bodyLimit >= 0 && static_cast<std::int64_t>(r.body.size()) >= r.bodyLimit) {
        // This request's share is complete: the helper has the rest. Aborting the transfer
        // from here is how a running request is cut short.
        bool over = static_cast<std::int64_t>(r.body.size()) > r.bodyLimit;
        r.body.resize(static_cast<std::size_t>(r.bodyLimit));
        r.limitReached = true;
        return over ? 0 : len;
    }
    return len;
}

void HlsTransfer::releaseRequest(Request& r) {
    if (reqs_[r.slot] == &r) reqs_[r.slot] = nullptr;
    std::erase(active_, &r);
    pool().release(&r);
}

void HlsTransfer::onDone(Request& r, CURLcode rc) {
    if (r.inSplit) return onPartDone(r, rc);
    std::size_t k = r.slot;
    std::string err = r.errorText(rc);
    bool rangeRejected = r.rangeRejected;
    long httpCode = r.responseCode();
    std::string body = std::move(r.body);
    releaseRequest(r);
    task_.dirty = true;

    if (rc == CURLE_OK) {
        const HlsEntry& e = stream_.playlist.entries[k];
        if (e.key >= 0 && !aes128Decrypt(body, stream_.keys[static_cast<std::size_t>(e.key)], e.iv))
            return ctx_.events.failed(task_, "cannot decrypt fragment " + std::to_string(k + 1) + " (wrong key?)");
        store(k, std::move(body));
        retries_[k] = 0;
        return fill();
    }
    if (rangeRejected) return ctx_.events.failed(task_, "the server ignores byte ranges, which this stream needs");
    retryFragment(k, rc, httpCode, err);
}

// A fragment's request failed: give up, or fetch it again after a pause.
void HlsTransfer::retryFragment(std::size_t k, CURLcode rc, long httpCode, const std::string& err) {
    Failure kind = classifyFailure(httpCode, rc);
    if (kind == Failure::Fatal) return ctx_.events.failed(task_, err);
    if (kind == Failure::Pushback) ++task_.ctlErrors;
    if (++retries_[k] > retryLimit(httpCode))
        return ctx_.events.failed(task_, "fragment " + std::to_string(k + 1) + ": " + err);
    retryAt_[k] = Clock::now() + retryDelay(retries_[k]);
    cursor_ = std::min(cursor_, k);
}

void HlsTransfer::markFetched(std::size_t k, std::int64_t bytes) {
    size_[k] = bytes;
    parkedBytes_ += bytes;
    fetchedWeight_ += weight(k);
}

// Appends entry k if every entry before it is in .part, else parks it on disk. The
// bookkeeping (what goes where) happens here; the disk lane does the writing, in order.
void HlsTransfer::store(std::size_t k, std::string&& body) {
    auto bytes = static_cast<std::int64_t>(body.size());
    if (k == appended_) {
        task_.lane.write(appendedBytes_, std::move(body));
        size_[k] = bytes;
        fetchedWeight_ += weight(k);
        appendedBytes_ += bytes;
        ++appended_;
        return appendParked();
    }
    task_.lane.writeFile(fragPath(k), std::move(body));
    markFetched(k, bytes);
}

// Appends the parked entries that are next in line. A parked file that went missing fails
// the download (and with it the sidecar update), so a resume re-scans what's really there.
void HlsTransfer::appendParked() {
    while (appended_ < size_.size() && size_[appended_] >= 0) {
        auto src = fragPath(appended_);
        auto bytes = size_[appended_];
        task_.lane.post([file = task_.file, failed = task_.ioFailed, src, offset = appendedBytes_, bytes] {
            if (*failed) return;
            std::ifstream f(src, std::ios::binary);
            std::string data(static_cast<std::size_t>(bytes), '\0');
            if (!f.read(data.data(), bytes) || !file->writeAt(offset, data.data(), data.size())) *failed = true;
        });
        parkedBytes_ -= bytes;
        appendedBytes_ += bytes;
        ++appended_;
        appendedFiles_.push_back(std::move(src));
    }
}

void HlsTransfer::clearRetries() {
    std::fill(retries_.begin(), retries_.end(), 0);
    std::fill(retryAt_.begin(), retryAt_.end(), Clock::time_point{});
}

void HlsTransfer::stop() {
    for (Request* r : active_) {
        reqs_[r->slot] = nullptr;
        cursor_ = std::min(cursor_, r->slot);
        pool().release(r);
    }
    active_.clear();
    asm_.clear();
}

void HlsTransfer::forget() { stop(); }  // the next begin() loads the playlist and prepares anew

// ---- reporting -----------------------------------------------------------------------------

std::int64_t HlsTransfer::downloaded() const {
    std::int64_t n = appendedBytes_ + parkedBytes_;
    for (const Request* r : active_) n += static_cast<std::int64_t>(r->body.size());
    for (const auto& [k, a] : asm_)
        for (const Part& p : a.parts) n += static_cast<std::int64_t>(p.body.size());  // finished pieces (running ones are in active_)
    return n;
}

// HLS sizes are only known once fetched: the total is extrapolated from the fetched
// entries' bytes per second of media, blended with a bitrate hint (yt-dlp's, or the master
// playlist's BANDWIDTH) that dominates early and fades as more is fetched. The entries are
// laid out on that scale as segments (finished runs merged) for the progress views.
void HlsTransfer::describe(DownloadInfo& i) const {
    const auto& entries = stream_.playlist.entries;
    const std::size_t n = entries.size();
    i.maxConnections = task_.maxConns;
    i.targetConnections = task_.allowedConnections();
    i.downloaded = downloaded();
    if (replaced_ >= 3) i.note = "The server slows its connections down: fdl keeps replacing the slow ones";
    if (n == 0) {  // playlist not loaded yet
        i.size = -1;
        return;
    }
    const double duration = totalWeight_;
    double hint = task_.req.expectedSize > 0 ? static_cast<double>(task_.req.expectedSize)
                  : stream_.bandwidth > 0 && mediaDuration_ > 0 ? static_cast<double>(stream_.bandwidth) / 8 * mediaDuration_
                                                                 : -1;
    // Bytes per second of media, from everything whose length is known: the fetched entries and
    // the ones in flight (their answers announce the length at once). That is exact for a
    // constant bitrate from the first second on; the bitrate hint is only for when nothing
    // announced a length yet. (A hint is usually the stream's *peak* bitrate, so blending it in
    // made the total, the percentage and the time left wrong for most of the download.)
    double bytes = static_cast<double>(appendedBytes_ + parkedBytes_), covered = fetchedWeight_;
    for (const Request* r : active_)
        if (r->contentLength > 0 && !r->inSplit) {
            bytes += static_cast<double>(r->contentLength);
            covered += weight(r->slot);
        }
    for (const auto& [k, a] : asm_) {
        bytes += static_cast<double>(a.total);
        covered += weight(k);
    }
    double estimate = covered > 0 && bytes > 0 && duration > 0 ? bytes * duration / covered : hint;
    std::int64_t size = appended_ == n ? appendedBytes_ : estimate > 0 ? static_cast<std::int64_t>(estimate) : -1;
    i.size = size;
    // The total is a guess until the last fragment: never let it fall below what is already
    // here. (Capping the byte count instead made the speed and time left collapse near the end,
    // where the guess is crossed, and a falling count even reset the rate estimate.)
    if (size >= 0 && appended_ != n && i.downloaded > size) size = i.downloaded + i.downloaded / 50;
    i.size = size;
    if (size <= 0) return;

    const double perWeight = static_cast<double>(size) / duration;
    const double connSpeed = !active_.empty() && task_.state == State::Downloading ? task_.speed / static_cast<double>(active_.size()) : 0;
    double at = 0;
    for (std::size_t k = 0; k < n; ++k) {
        auto start = static_cast<std::int64_t>(at * perWeight);
        at += weight(k);
        auto end = static_cast<std::int64_t>(at * perWeight) - 1;
        if (end < start) continue;  // init sections take no time
        if (k < appended_ || size_[k] >= 0) {
            if (!i.segments.empty() && !i.conns.back().active && i.segments.back().end + 1 == start) {
                i.segments.back().end = end;  // extend the finished run
                i.segments.back().downloaded = end - i.segments.back().start + 1;
            } else {
                i.segments.push_back({start, end, end - start + 1});
                i.conns.push_back({});
            }
        } else if (const Request* r = reqs_[k]; r || asm_.count(k)) {
            std::int64_t got = r ? static_cast<std::int64_t>(r->body.size()) : 0;
            if (auto a = asm_.find(k); a != asm_.end()) {  // a fragment in pieces: all of them count
                got = 0;
                for (const Part& p : a->second.parts) got += static_cast<std::int64_t>(p.body.size());
                for (const Part& p : a->second.parts) got += p.req ? static_cast<std::int64_t>(p.req->body.size()) : 0;
            }
            i.segments.push_back({start, end, std::min<std::int64_t>(got, end - start + 1)});
            i.conns.push_back({true, connSpeed, retries_[k]});
        }
    }
}

nlohmann::json HlsTransfer::resumeRecord() const {
    return {{"hls", true}, {"entries", size_.size()}, {"appended", appended_}, {"bytes", appendedBytes_}};
}

// Parked files already appended are deleted once a sidecar covering them is queued (it is
// written first): a crash in between only costs re-appending them, never data.
void HlsTransfer::resumeRecordQueued() {
    if (appendedFiles_.empty()) return;
    task_.lane.post([files = std::move(appendedFiles_), failed = task_.ioFailed] {
        if (*failed) return;
        std::error_code ec;
        for (const auto& p : files) fs::remove(p, ec);
    });
    appendedFiles_.clear();
}

}  // namespace fdl

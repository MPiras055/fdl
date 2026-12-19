#include "fdl/service/media/MediaJob.hpp"

#include <algorithm>
#include <cmath>

#include <QFile>
#include <QSaveFile>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>

#include <nlohmann/json.hpp>

#include "fdl/service/media/Languages.hpp"
#include "fdl/service/media/MediaResolver.hpp"
#include "fdl/service/media/YtdlpJob.hpp"
#include "fdl/net/Url.hpp"

namespace fs = std::filesystem;

namespace fdl {

namespace {
constexpr std::int64_t kYoutubeChunk = std::int64_t{10} * 1024 * 1024;  // YouTube throttles bigger requests
constexpr int kMaxRefreshes = 3;

QString phaseLabel(PostProcess p) {
    switch (p) {
    case PostProcess::Merge: return QObject::tr("Merging video and audio");
    case PostProcess::Remux: return QObject::tr("Remuxing audio");
    case PostProcess::Repack: return QObject::tr("Remuxing");
    case PostProcess::ToMp3: return QObject::tr("Converting to MP3");
    case PostProcess::ToAac: return QObject::tr("Converting to M4A");
    case PostProcess::None: break;
    }
    return {};
}

bool looksExpired(const std::string& err) {
    return err.find("403") != std::string::npos || err.find("410") != std::string::npos;
}

bool fileExists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

fs::path withSuffix(fs::path p, const char* suffix) {
    p += suffix;
    return p;
}

std::optional<std::string> readFile(const fs::path& p) {
    QFile in(QString::fromStdString(p.string()));
    if (!in.open(QIODevice::ReadOnly)) return std::nullopt;
    return in.readAll().toStdString();
}

bool writeFile(const fs::path& p, const std::string& text) {
    QSaveFile out(QString::fromStdString(p.string()));
    return out.open(QIODevice::WriteOnly) && out.write(text.data(), qint64(text.size())) == qint64(text.size()) && out.commit();
}
}  // namespace

MediaJob::MediaJob(DownloadRequest req, Engine& engine, MediaResolver& resolver, const Settings& settings,
                   QObject* parent)
    : ExternalJob(parent), req_(std::move(req)), engine_(engine), resolver_(resolver), settings_(settings) {
    try {
        auto j = nlohmann::json::parse(req_.handlerData.empty() ? "{}" : req_.handlerData);
        option_ = j.value("format", std::string{"best"});
        title_ = j.value("title", std::string{});
        audio_ = j.value("audio", std::string{});
        subsAsSrt_ = j.value("subFormat", std::string{}) == "srt";
        if (auto s = j.find("subs"); s != j.end() && s->is_array())
            for (const auto& l : *s)
                if (l.is_string() && subs_.size() + 2 < std::size_t(kMaxParts)) subs_.push_back(l.get<std::string>());
        if (auto c = j.find("cookies"); c != j.end() && c->is_array()) cookiesJson_ = c->dump();
        pageUrl_ = j.value("pageUrl", std::string{});
    } catch (...) {
        option_ = "best";
    }
}

std::filesystem::path MediaJob::plannedPath(const MediaInfo& info, const DownloadRequest& req, const Settings& settings) {
    nlohmann::json j = nlohmann::json::parse(req.handlerData.empty() ? "{}" : req.handlerData, nullptr, false);
    if (!j.is_object()) j = nlohmann::json::object();
    std::string audio = j.value("audio", std::string{});
    auto sel = selectMedia(info, j.value("format", std::string{"best"}),
                           audio.empty() ? preferredAudioLanguage(audioTracks(info)) : audio);
    if (!sel) return {};
    MediaInfo named = info;  // the page title beats e.g. "master" from a bare playlist URL
    if (auto title = j.value("title", std::string{}); !title.empty()) {
        named.title = title;
        named.id.clear();  // a real title says what it is; yt-dlp's id ("794359") only adds noise
    }
    fs::path dir = req.dir.empty() ? settings.dirFor("media." + sel->ext) : fs::path(req.dir);
    return dir / mediaFileName(named, sel->ext);
}

MediaJob::~MediaJob() {
    if (ffmpeg_ && ffmpeg_->state() != QProcess::NotRunning) {
        ffmpegStopping_ = true;
        ffmpeg_->kill();
        ffmpeg_->waitForFinished(2000);
    }
}

bool MediaJob::running() const {
    if (fallback_) return fallback_->running();
    return !paused_ && (phase_ == Phase::Resolving || phase_ == Phase::Downloading || phase_ == Phase::PostProcessing);
}

void MediaJob::start() {
    rate_.reset();
    paused_ = false;
    error_.clear();
    if (fallback_) return fallback_->start();
    if (phase_ == Phase::Done || phase_ == Phase::PostProcessing || phase_ == Phase::Resolving) return;
    if (haveSelection_ && allPartsDone()) return startPostProcess();
    if (haveSelection_) {
        for (auto& p : parts_)
            if (!p.done) {
                if (p.added) engine_.resume(p.id);
            }
        if (std::any_of(parts_.begin(), parts_.end(), [](const Part& p) { return !p.done && !p.added; })) addParts();
        phase_ = Phase::Downloading;
        return publish();
    }
    resolve(false);
}

// `fromPage`: ask for the links through the page the video was found on (its address and the
// browser's session were saved with the download), not through the address that has expired.
void MediaJob::resolve(bool fresh, bool fromPage) {
    phase_ = Phase::Resolving;
    publish();
    QPointer<MediaJob> self(this);
    const std::string& target = fromPage ? pageUrl_ : req_.url;
    resolver_.resolve(
        QString::fromStdString(target), {fromPage ? pageUrl_ : req_.referrer, req_.userAgent, cookiesJson_},
        [self](const std::optional<MediaInfo>& info, const QString& err) {
            if (self) self->onResolved(info, err);
        },
        fresh);
}

void MediaJob::onResolved(const std::optional<MediaInfo>& info, const QString& error) {
    refreshing_ = false;
    if (paused_) {
        phase_ = haveSelection_ ? Phase::Downloading : Phase::Idle;
        return publish();
    }
    if (!info) {
        // The saved address is dead: the page it was found on may still give fresh links.
        if (!refreshCause_.empty() && !triedPage_ && !pageUrl_.empty() && pageUrl_ != req_.url) {
            triedPage_ = true;
            refreshing_ = true;
            return resolve(true, true);
        }
        if (refreshCause_.empty()) return fail(error);
        // Some sites hand out links that die after a few hours; only the page in
        // the browser can make new ones. Re-adding the video from there continues this job.
        return fail(tr("the stream links expired (%1) and fresh ones could not be fetched (%2)%3. Open the video page "
                       "in the browser again and download it once more: fdl continues where it stopped.")
                        .arg(QString::fromStdString(refreshCause_), error,
                             pageUrl_.empty() || pageUrl_ == req_.url ? QString() : tr(", also not from its page")));
    }
    refreshCause_.clear();
    triedPage_ = false;
    media_ = *info;
    if (title_.empty()) title_ = media_.title;

    auto sel = selectMedia(media_, option_, audio_.empty() ? preferredAudioLanguage(audioTracks(media_)) : audio_);
    if (!sel) {
        // Streams fdl can't fetch itself (DASH etc.): let yt-dlp do all of it.
        QStringList args{QStringLiteral("-N"), QString::number(settings_.connections)};  // parallel fragments
        for (const auto& a : ytdlpArgsFor(option_)) args << QString::fromStdString(a);
        if (!subs_.empty()) {  // as separate files, like fdl's own downloads
            QStringList langs;
            for (const auto& l : subs_) langs << QString::fromStdString(l);
            args << QStringLiteral("--write-subs") << QStringLiteral("--sub-langs") << langs.join(u',');
        }
        if (!title_.empty()) {  // name it after the page, not e.g. "master" (overrides the default -o)
            auto name = QString::fromStdString(sanitizeFileName(title_)).left(150).replace('%', QStringLiteral("%%"));
            args << QStringLiteral("-o") << name + QStringLiteral(".%(ext)s");
        }
        fs::path dir = req_.dir.empty() ? settings_.dirFor("video.mp4") : fs::path(req_.dir);
        fallback_ = new YtdlpJob(req_, QString::fromStdString(dir.string()), settings_.speedLimit, args, this);
        connect(fallback_, &ExternalJob::updated, this, &ExternalJob::updated);
        phase_ = Phase::Fallback;
        fallback_->start();
        return;
    }
    bool refresh = haveSelection_;
    sel_ = *sel;
    haveSelection_ = true;

    if (!refresh) {
        fs::path planned = plannedPath(media_, req_, settings_);
        fs::path dir = planned.parent_path();
        std::error_code ec;
        fs::create_directories(dir, ec);
        // A restored job keeps its name (so its parts are found again); a new one avoids clashes.
        bool restored = !req_.fileName.empty() && fs::path(req_.fileName).extension() == "." + sel_.ext;
        final_ = restored ? dir / req_.fileName : uniquePath(planned);
        temp_ = dir / (final_.stem().string() + ".fdltmp." + sel_.ext);
    }

    std::vector<MediaFormat> streams;
    if (sel_.video) streams.push_back(*sel_.video);
    if (sel_.audio) streams.push_back(*sel_.audio);
    const std::size_t mediaParts = streams.size();
    for (const auto& lang : subs_) {
        auto it = std::find_if(media_.subtitles.begin(), media_.subtitles.end(),
                               [&](const MediaSubtitle& s) { return s.language == lang; });
        if (it == media_.subtitles.end()) continue;
        MediaFormat f;
        f.id = "sub-" + lang;
        f.language = lang;
        f.url = it->url;
        f.ext = it->ext;
        f.protocol = it->hls ? "m3u8_native" : "https";
        // Subtitle entries carry no headers of their own; the site expects the video's.
        f.headers = streams.front().headers;
        f.cookies = streams.front().cookies;
        streams.push_back(std::move(f));
    }
    parts_.resize(streams.size());
    for (std::size_t k = 0; k < streams.size(); ++k) {
        Part& p = parts_[k];
        p.id = partId(req_.id, int(k));
        p.fmt = streams[k];
        p.sub = k >= mediaParts;
        p.path = p.sub ? final_.parent_path() / (final_.stem().string() + "." + sanitizeFileName(p.fmt.language) + "." + p.fmt.ext)
                 : sel_.post == PostProcess::None
                     ? final_
                     : final_.parent_path() / (final_.stem().string() + ".f" + sanitizeFileName(p.fmt.id) + "." + p.fmt.ext);
    }
    for (auto& p : parts_)
        if (p.sub && subsAsSrt_ && p.fmt.ext == "vtt") p.srt = fs::path(p.path).replace_extension(".srt");
    addParts();
}

// HLS subtitles arrive as concatenated WebVTT segments (keep one header); SRT is converted
// from that. Not fatal: the subtitle as served is still better than none.
void MediaJob::finishSubtitle(Part& p) {
    if (!p.fmt.hls() && p.srt.empty()) return;
    auto text = readFile(p.path);
    if (!text) return;
    std::string vtt = p.fmt.hls() ? joinWebVtt(*text) : *text;
    if (p.srt.empty()) {
        if (vtt != *text) writeFile(p.path, vtt);
        return;
    }
    std::error_code ec;
    if (writeFile(p.srt, webVttToSrt(vtt))) fs::remove(p.path, ec);
    else p.srt.clear();  // keep the .vtt
}

void MediaJob::addParts() {
    phase_ = Phase::Downloading;
    for (auto& p : parts_) {
        if (p.done) continue;
        // Finished in an earlier session: the engine renamed it and dropped its resume data.
        if (!p.srt.empty() && fileExists(p.srt)) {
            p.done = true;
            continue;
        }
        if (fileExists(p.path) && !fileExists(withSuffix(p.path, ".part")) && !fileExists(withSuffix(p.path, ".fdl.json"))) {
            p.done = true;
            continue;
        }
        if (p.added) engine_.remove(p.id, false);  // stale URL: re-add with the fresh one
        DownloadRequest r;
        r.id = p.id;
        r.url = p.fmt.url;
        r.dir = p.path.parent_path().string();
        r.fileName = p.path.filename().string();
        r.headers = p.fmt.headers;
        r.cookies = p.fmt.cookies;
        r.proxy = req_.proxy;
        r.connections = connectionsFor(p);
        // Not the raw id: for generic pages it carries the access token, which changes when
        // the links are renewed, and resume must still find the parts.
        r.resumeKey = "media:" + media_.extractor + ":" + stableMediaId(media_.id) + ":" + p.fmt.id;
        if (p.fmt.hls()) {
            r.protocol = "hls";
            r.expectedSize = p.fmt.filesize > 0 ? p.fmt.filesize
                             : p.fmt.tbr > 0 && media_.duration > 0 ? std::int64_t(p.fmt.tbr * 125 * media_.duration)  // kbit/s -> B
                                                                    : -1;
        }
        else r.maxRequestSize = p.fmt.chunkSize > 0 ? p.fmt.chunkSize : (media_.extractor == "Youtube" ? kYoutubeChunk : 0);
        engine_.add(r);
        p.added = true;
        p.info = DownloadInfo{};
        p.info.id = p.id;
    }
    if (allPartsDone()) return startPostProcess();
    publish();
}

bool MediaJob::allPartsDone() const {
    return !parts_.empty() && std::all_of(parts_.begin(), parts_.end(), [](const Part& p) { return p.done; });
}

void MediaJob::onPartEvent(const DownloadInfo& i) {
    auto it = std::find_if(parts_.begin(), parts_.end(), [&](const Part& p) { return p.id == i.id; });
    if (it == parts_.end() || phase_ != Phase::Downloading) return;
    it->info = i;
    if (i.state == State::Completed) {
        // The engine may have dodged a name taken by some other file ("x (1).mp4").
        if (!i.path.empty()) it->path = i.path;
        if (it->sub) finishSubtitle(*it);
        it->done = true;
    }
    if (i.state == State::Failed) {
        // The cap is for refreshes that bring nothing: a long download may need new links every few
        // minutes, as long as each set of links got somewhere.
        std::int64_t got = 0;
        for (const auto& p : parts_) got += p.done ? std::max<std::int64_t>(partSize(p), 0) : p.info.downloaded;
        if (got > refreshedAt_ + (2 << 20)) refreshes_ = 0;
        if (looksExpired(i.error) && refreshes_ < kMaxRefreshes && !paused_ && !refreshing_) {
            ++refreshes_;
            refreshedAt_ = got;
            triedPage_ = false;
            refreshing_ = true;
            refreshCause_ = i.error;
            for (auto& p : parts_)
                if (!p.done && p.id != i.id) engine_.pause(p.id);
            return resolve(true);  // fresh URLs; parts resume via their resume key
        }
        for (auto& p : parts_)
            if (!p.done) engine_.pause(p.id);
        return fail(tr("stream download failed: %1").arg(QString::fromStdString(i.error)));
    }
    if (allPartsDone()) return startPostProcess();
    publish();
}

void MediaJob::startPostProcess() {
    if (sel_.post == PostProcess::None) {
        phase_ = Phase::Done;
        return publish();
    }
    QString exe = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (exe.isEmpty()) return fail(tr("ffmpeg is needed to merge/convert the streams; please install it"));

    auto q = [](const fs::path& p) { return QString::fromStdString(p.string()); };
    QStringList args{QStringLiteral("-y"), QStringLiteral("-nostdin"), QStringLiteral("-hide_banner"),
                     QStringLiteral("-loglevel"), QStringLiteral("error"), QStringLiteral("-nostats"),
                     QStringLiteral("-progress"), QStringLiteral("pipe:1")};
    const fs::path& first = parts_[0].path;
    switch (sel_.post) {
    case PostProcess::Merge:
        args << "-i" << q(first) << "-i" << q(parts_[1].path) << "-map" << "0:v:0" << "-map" << "1:a:0" << "-c" << "copy";
        if (sel_.ext == "mp4") args << "-movflags" << "+faststart";
        break;
    case PostProcess::Remux:
        args << "-i" << q(first) << "-map" << "0:a:0" << "-c" << "copy";
        break;
    case PostProcess::Repack:
        args << "-i" << q(first) << "-map" << "0:v?" << "-map" << "0:a?" << "-c" << "copy";
        if (sel_.ext == "mp4") args << "-movflags" << "+faststart";
        break;
    case PostProcess::ToMp3:
        args << "-i" << q(first) << "-map" << "0:a:0" << "-c:a" << "libmp3lame" << "-q:a" << "2";
        break;
    case PostProcess::ToAac:
        args << "-i" << q(first) << "-map" << "0:a:0" << "-c:a" << "aac" << "-b:a" << "192k";
        break;
    case PostProcess::None: break;
    }
    if (!title_.empty()) args << "-metadata" << QStringLiteral("title=%1").arg(QString::fromStdString(title_));
    args << q(temp_);

    delete ffmpeg_;
    ffmpeg_ = new QProcess(this);
    ffmpegStopping_ = false;
    ffmpegDoneUs_ = 0;
    ffmpegError_.clear();
    connect(ffmpeg_, &QProcess::readyReadStandardOutput, this, [this] {
        while (ffmpeg_->canReadLine()) {
            auto line = ffmpeg_->readLine().trimmed();
            if (line.startsWith("out_time_us=")) ffmpegDoneUs_ = line.mid(12).toLongLong();
        }
        publish();
    });
    connect(ffmpeg_, &QProcess::readyReadStandardError, this, [this] {
        for (const auto& l : QString::fromUtf8(ffmpeg_->readAllStandardError()).split('\n'))
            if (!l.trimmed().isEmpty()) ffmpegError_ = l.trimmed();
    });
    connect(ffmpeg_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) { onFfmpegFinished(code); });
    connect(ffmpeg_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) fail(tr("cannot start ffmpeg"));
    });
    phase_ = Phase::PostProcessing;
    publish();
    ffmpeg_->start(exe, args);
}

void MediaJob::onFfmpegFinished(int exitCode) {
    if (ffmpegStopping_) return;  // paused or removed
    std::error_code ec;
    if (exitCode != 0) {
        fs::remove(temp_, ec);
        return fail(tr("ffmpeg: %1").arg(ffmpegError_.isEmpty() ? QString::number(exitCode) : ffmpegError_));
    }
    fs::rename(temp_, final_, ec);
    if (ec) return fail(tr("cannot rename merged file: %1").arg(QString::fromStdString(ec.message())));
    for (const auto& p : parts_)
        if (!p.sub) fs::remove(p.path, ec);
    phase_ = Phase::Done;
    publish();
}

void MediaJob::stop() {
    paused_ = true;
    if (fallback_) return fallback_->stop();
    switch (phase_) {
    case Phase::Resolving:
        break;  // onResolved() sees paused_
    case Phase::Downloading:
        for (auto& p : parts_)
            if (!p.done && p.added) engine_.pause(p.id);
        break;
    case Phase::PostProcessing:
        ffmpegStopping_ = true;
        ffmpeg_->kill();
        phase_ = Phase::Downloading;  // all parts done: start() redoes the merge
        break;
    default:
        return;
    }
    publish();
}

void MediaJob::remove(bool deleteFiles) {
    paused_ = true;
    if (fallback_) fallback_->remove(deleteFiles);
    if (ffmpeg_ && ffmpeg_->state() != QProcess::NotRunning) {
        ffmpegStopping_ = true;
        ffmpeg_->kill();
        ffmpeg_->waitForFinished(2000);
    }
    for (auto& p : parts_)
        if (p.added) engine_.remove(p.id, deleteFiles);
    if (!deleteFiles) return;
    std::error_code ec;
    fs::remove(temp_, ec);
    for (const auto& p : parts_) {
        // Everything a part leaves behind, also when the engine never got as far as naming it.
        fs::remove(withSuffix(p.path, ".part"), ec);
        fs::remove(withSuffix(p.path, ".fdl.json"), ec);
        fs::remove_all(withSuffix(p.path, ".fdlfrags"), ec);
        if (p.sub || sel_.post != PostProcess::None) fs::remove(p.path, ec);
        if (!p.srt.empty()) fs::remove(p.srt, ec);
    }
}

void MediaJob::fail(const QString& error) {
    error_ = error.toStdString();
    phase_ = haveSelection_ ? Phase::Downloading : Phase::Idle;  // resume() retries from there
    paused_ = true;
    publish();
}

std::int64_t MediaJob::partSize(const Part& p) const {
    if (p.info.size >= 0) return p.info.size;
    if (p.done) {
        std::error_code ec;
        auto s = fs::file_size(p.path, ec);
        if (!ec) return static_cast<std::int64_t>(s);
    }
    if (p.fmt.filesize > 0) return p.fmt.filesize;
    // Streams whose size nobody knows yet (HLS): bitrate x duration, so the job's progress
    // doesn't sit at 0% until every part has fetched its first fragment.
    const double kbps = p.fmt.tbr > 0 ? p.fmt.tbr : p.fmt.abr;
    return kbps > 0 && media_.duration > 0 ? static_cast<std::int64_t>(kbps * 125 * media_.duration) : -1;
}

// One connection budget per download (the setting, or the request's own), shared by its
// streams by size: video and audio each opening the full amount doubled the load on one
// server (32 connections at the default of 16) and made it throttle all of them.
int MediaJob::connectionsFor(const Part& p) const {
    const int total = std::clamp(req_.connections > 0 ? req_.connections : settings_.connections, 1, 32);
    if (p.sub) return 1;
    double mine = 0, all = 0;
    int streams = 0;
    for (const auto& q : parts_) {
        if (q.sub || q.done) continue;
        ++streams;
        const auto size = static_cast<double>(std::max<std::int64_t>(partSize(q), 1));
        all += size;
        if (&q == &p) mine = size;
    }
    if (streams <= 1 || all <= 0) return total;
    const int share = static_cast<int>(std::lround(total * mine / all));
    return std::clamp(share, std::min(2, total), std::max(1, total - 2));
}

void MediaJob::publish() {
    DownloadInfo i;
    i.id = req_.id;
    i.url = req_.url;
    i.path = final_.empty() ? std::string{} : final_.string();
    i.fileName = !final_.empty() ? final_.filename().string() : title_;
    i.resumable = true;
    if (refreshing_) i.note = tr("Getting fresh links (%1 of %2)").arg(refreshes_).arg(kMaxRefreshes).toStdString();

    std::int64_t offset = 0;
    bool sizeKnown = !parts_.empty();
    double waitMs = 0;
    State partsState = State::Paused;
    bool anyDownloading = false, anyProbing = false, anyQueued = false;
    for (const auto& p : parts_) {
        std::int64_t size = partSize(p);
        if (size < 0) sizeKnown = false;
        i.downloaded += p.done ? std::max<std::int64_t>(size, 0) : p.info.downloaded;
        i.activeConnections += p.done ? 0 : p.info.activeConnections;
        i.targetConnections += p.done ? 0 : p.info.targetConnections;
        i.maxConnections += p.info.maxConnections;
        i.wireBytes += p.info.wireBytes;
        i.requests += p.info.requests;
        if (i.note.empty() && !p.done) i.note = p.info.note;
        i.failedRequests += p.info.failedRequests;
        i.newConnections += p.info.newConnections;
        waitMs += p.info.avgWaitMs * p.info.requests;
        // One file map for both streams: the audio part is drawn after the video part.
        if (p.info.segments.empty() && p.done && size > 0) {
            i.segments.push_back({offset, offset + size - 1, size});
            i.conns.push_back({});
        }
        for (std::size_t k = 0; k < p.info.segments.size(); ++k) {
            Segment s = p.info.segments[k];
            s.start += offset;
            if (s.end >= 0) s.end += offset;
            i.segments.push_back(s);
            i.conns.push_back(k < p.info.conns.size() ? p.info.conns[k] : ConnInfo{});
        }
        offset += std::max<std::int64_t>(size, 0);
        if (!p.done) {
            anyDownloading |= p.info.state == State::Downloading;
            anyProbing |= p.info.state == State::Probing;
            anyQueued |= p.info.state == State::Queued;
        }
    }
    i.size = sizeKnown ? offset : -1;
    i.avgWaitMs = i.requests > 0 ? waitMs / i.requests : 0;
    // The speed and time left shown come from the whole job's byte count, smoothed: the parts'
    // own rates (video and audio, each a few seconds' average) would add up to a jumpy number.
    const auto now = std::chrono::steady_clock::now();
    rate_.sample(i.downloaded, now);
    if (anyDownloading) {
        i.speed = rate_.bytesPerSecond();
        if (i.size > 0) i.eta = rate_.eta(i.size - i.downloaded, now);
    }
    if (anyDownloading) partsState = State::Downloading;
    else if (anyProbing) partsState = State::Probing;
    else if (anyQueued && !paused_) partsState = State::Queued;

    switch (phase_) {
    case Phase::Idle: i.state = error_.empty() ? State::Paused : State::Failed; break;
    case Phase::Resolving: i.state = State::Probing; break;
    case Phase::Downloading:
        i.state = !error_.empty() ? State::Failed : paused_ && !anyDownloading ? State::Paused : partsState;
        break;
    case Phase::PostProcessing: i.state = State::Extracting; break;
    case Phase::Done: i.state = State::Completed; break;
    case Phase::Failed: i.state = State::Failed; break;
    case Phase::Fallback: return;  // the yt-dlp job reports for us
    }
    i.error = error_;
    if (sel_.post != PostProcess::None && (phase_ == Phase::PostProcessing || phase_ == Phase::Done)) {
        i.extract.active = true;
        i.extract.phase = phaseLabel(sel_.post).toStdString();
        i.extract.total = media_.duration > 0 ? static_cast<std::int64_t>(media_.duration * 1e6) : -1;
        i.extract.done = phase_ == Phase::Done ? i.extract.total : ffmpegDoneUs_;
        i.extract.current = i.fileName;
        i.extract.destDir = final_.parent_path().string();
    }
    emit updated(i);
}

}  // namespace fdl

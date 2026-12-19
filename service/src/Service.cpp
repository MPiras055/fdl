#include "fdl/service/Service.hpp"

#include "fdl/model/ErrorText.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <nlohmann/json.hpp>

#include "fdl/net/Url.hpp"
#include "fdl/service/Protocol.hpp"
#include "fdl/service/media/Languages.hpp"
#include "fdl/service/media/MediaJob.hpp"
#include "fdl/service/media/MediaResolver.hpp"
#include "fdl/service/media/YtdlpJob.hpp"
#ifdef FDL_HAVE_TORRENT
#include "fdl/service/torrent/TorrentJob.hpp"
#endif
#include "fdl/service/platform/Notify.hpp"
#include "fdl/service/update/Updater.hpp"
#include "fdl/Version.hpp"
#include <QStandardPaths>

namespace fdl {

using nlohmann::json;

bool isTorrentAddress(const std::string& url) {
    if (url.rfind("magnet:", 0) == 0) return true;
    std::string path = url.substr(0, url.find_first_of("?#"));
    return path.size() > 8 && path.compare(path.size() - 8, 8, ".torrent") == 0;
}

namespace {

std::int64_t nowSecs() { return QDateTime::currentSecsSinceEpoch(); }

std::string str(const json& j, const char* key) {
    auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

// handlerData is JSON text; unreadable = nothing.
json parseData(const std::string& text) {
    auto j = json::parse(text, nullptr, false);
    return j.is_object() ? j : json::object();
}

MediaResolver::Context sessionOf(const json& o) {
    auto cookies = o.find("cookies");
    return {str(o, "referrer"), str(o, "userAgent"),
            cookies != o.end() && cookies->is_array() ? cookies->dump() : std::string{}};
}

// The option to use now for what was chosen before: the same one if it's still offered,
// else the nearest lower quality in the same container. "" = nothing suitable.
std::string resolveOption(const std::vector<MediaOption>& options, const std::string& wanted) {
    if (wanted.empty() || wanted == "auto") return "best";
    for (const auto& o : options)
        if (o.id == wanted) return o.id;
    // "v720-mp4" -> container "mp4", height 720
    auto dash = wanted.find('-');
    if (wanted.size() < 3 || wanted[0] != 'v' || dash == std::string::npos) return {};
    int height = std::atoi(wanted.c_str() + 1);
    std::string container = wanted.substr(dash);
    const MediaOption* best = nullptr;
    for (const auto& o : options)
        if (o.kind == "video" && o.id.size() > container.size() &&
            o.id.compare(o.id.size() - container.size(), container.size(), container) == 0 && o.height <= height &&
            (!best || o.height > best->height))
            best = &o;
    return best ? best->id : std::string{};
}

}  // namespace

// ---- start and stop ------------------------------------------------------------------------

Service::Service(std::unique_ptr<Store> store, QObject* parent) : QObject(parent), store_(std::move(store)) {
    settings_ = Settings::defaults();
    if (auto saved = store_->setting("settings")) {
        try {
            settings_ = json::parse(*saved).get<Settings>();
        } catch (const std::exception&) {
            settings_ = Settings::defaults();  // unreadable: start from defaults
        }
    }
    if (auto saved = store_->setting("habits")) {
        try {
            habits_ = Habits::fromJson(json::parse(*saved));
        } catch (const std::exception&) {
            habits_ = Habits{};  // unreadable: learn again
        }
    }
    // Smart downloads became the default: carry older installs (saved as "off" before it existed) over once.
    if (!store_->setting("smartDefaultApplied")) {
        settings_.smartDownloads = true;
        saveSettings();
        store_->setSetting("smartDefaultApplied", "1");
    }
    // The default max connections went from 8 to 16: move installs that still have the old default.
    if (!store_->setting("connections16Applied")) {
        if (settings_.connections == 8) settings_.connections = 16;
        saveSettings();
        store_->setSetting("connections16Applied", "1");
    }
    engine_ = std::make_unique<Engine>(settings_);
    resolver_ = new MediaResolver(*engine_, this);
    setupUpdater();

    // Engine events arrive on the engine thread; hop to the Qt thread.
    engine_->onEvent([this](const DownloadInfo& i) {
        QMetaObject::invokeMethod(this, [this, i] { onEngineEvent(i); }, Qt::QueuedConnection);
    });

    // Restore history. Downloads that were active when we quit go back into the queue.
    for (auto& rec : store_->all()) {
        if (rec.state == State::Extracting) rec.state = State::Completed;  // download itself was done
        Row row;
        row.rec = rec;
        row.info.id = rec.id;
        row.info.url = rec.request.url;
        row.info.path = rec.path;
        row.info.fileName = rec.path.empty() ? rec.request.fileName : QFileInfo(QString::fromStdString(rec.path)).fileName().toStdString();
        row.info.size = rec.size;
        row.info.downloaded = rec.downloaded;
        row.info.state = rec.state;
        row.info.error = rec.error;
        rows_[rec.id] = std::move(row);
        if (rec.state == State::Completed) continue;
        bool wasActive = rec.state == State::Queued || rec.state == State::Downloading || rec.state == State::Probing;
        if (!rec.request.handler.empty()) {  // yt-dlp / media: driven by an ExternalJob
            if (wasActive) resume(rec.id);
            continue;
        }
        DownloadRequest req = rec.request;
        req.id = rec.id;
        req.startPaused = !wasActive;
        engine_->add(req);
    }

    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        if (++ticks_ % 5 != 0) return;  // save progress now and then, in case we get killed
        for (const auto& [id, r] : rows_)
            if (r.info.state == State::Downloading) persist(r);
    });
    timer->start(1000);
}

Service::~Service() {
    engine_->shutdown();
    // External jobs die with us. Disconnect first so their rows keep the "active" state
    // and restart on the next launch, like engine downloads do.
    for (auto& [id, job] : jobs_) {
        job->disconnect(this);
        delete job;
    }
    for (const auto& [id, r] : rows_) persist(r);
}

void Service::persist(const Row& row) {
    try {
        store_->upsert(row.rec);
    } catch (const std::exception& e) {
        emit notice(tr("Database error"), QString::fromUtf8(e.what()), true);
    }
}

void Service::saveSettings() { store_->setSetting("settings", json(settings_).dump()); }
void Service::saveHabits() { store_->setSetting("habits", habits_.toJson().dump()); }

void Service::applySettings() {
    engine_->setSettings(settings_);
#ifdef FDL_HAVE_TORRENT
    TorrentJob::setSpeedLimit(settings_.speedLimit);
#endif
}

void Service::setSettings(Settings s, bool forgetHabits) {
    settings_ = std::move(s);
    saveSettings();
    if (forgetHabits) {
        habits_ = Habits{};
        saveHabits();
    }
    applySettings();
    emit settingsChanged();
}

void Service::setSmart(bool on) {
    if (settings_.smartDownloads == on) return;
    settings_.smartDownloads = on;
    saveSettings();
    emit settingsChanged();
}

void Service::rememberSubtitleChoice(const std::vector<std::string>& languages, const std::string& format) {
    if (languages == settings_.subtitleLanguages && format == settings_.subtitleFormat) return;
    settings_.subtitleLanguages = languages;
    settings_.subtitleFormat = format == "srt" ? "srt" : "vtt";
    saveSettings();
    emit settingsChanged();
}

// ---- engine events -------------------------------------------------------------------------

void Service::onEngineEvent(const DownloadInfo& info) {
    if (MediaJob::isPartId(info.id)) {  // hidden stream download of a media job
        auto it = jobs_.find(MediaJob::parentOf(info.id));
        if (it != jobs_.end())
            if (auto* job = qobject_cast<MediaJob*>(it->second)) job->onPartEvent(info);
        return;
    }
    auto it = rows_.find(info.id);
    if (it == rows_.end()) return;  // removed meanwhile
    Row& r = it->second;
    const State before = r.rec.state;
    const std::string pathBefore = r.rec.path;
    const std::int64_t oldSize = r.info.size, oldDone = r.info.downloaded;
    r.info = info;
    if (info.size < 0 && info.downloaded == 0 && info.state != State::Completed) {
        // No numbers yet (not started this session, or still connecting): keep what we
        // restored from the database instead of flashing back to 0%.
        r.info.size = oldSize;
        r.info.downloaded = oldDone;
    }
    r.rec.size = r.info.size;
    r.rec.downloaded = r.info.downloaded;
    r.rec.state = info.state;
    if (!info.path.empty() && info.path != pathBefore) {
        r.rec.path = info.path;
        QFileInfo fi(QString::fromStdString(info.path));
        r.rec.request.dir = fi.absolutePath().toStdString();
        r.rec.request.fileName = fi.fileName().toStdString();
        const Category* c = settings_.categoryFor(r.rec.request.fileName);
        r.rec.category = c ? c->name : std::string{};
    }
    std::string error = info.state == State::Failed ? info.error : std::string{};
    const bool structural = info.state != before || info.path != pathBefore || error != r.rec.error;
    // Windows get progress as it comes (the bar moves smoothly), but the speed and time left
    // are refreshed once a second only: faster, they just flicker.
    const auto now = std::chrono::steady_clock::now();
    auto& pace = lastSent_[info.id];
    if (structural || now - pace.numbersAt >= std::chrono::milliseconds(1000)) {
        pace.numbersAt = now;
        pace.speed = info.speed;
        pace.eta = info.eta;
    } else {
        r.info.speed = pace.speed;
        r.info.eta = pace.eta;
    }
    if (structural || now - pace.sent >= std::chrono::milliseconds(200)) {
        pace.sent = now;
        emit rowChanged(info.id);
    }
    if (!structural) return;
    r.rec.error = error;

    if (info.state == State::Completed) r.rec.finishedAt = nowSecs();
    persist(r);
    if (before != info.state) {
        if (info.state == State::Completed && !info.extract.error.empty())
            emit notice(tr("Downloaded, but extraction failed"), QString::fromStdString(info.fileName + ": " + info.extract.error), true);
        else if (info.state == State::Completed)
            emit notice(info.extract.active ? tr("Download complete and extracted") : tr("Download complete"),
                        QString::fromStdString(info.fileName), false);
        else if (info.state == State::Failed)
            emit notice(tr("Download failed"), QString::fromStdString(info.fileName + ": " + info.error), true);
    }
}

// ---- controlling downloads -----------------------------------------------------------------

ExternalJob* Service::externalJob(const Row& row) {
    const auto& handler = row.rec.request.handler;
    if (handler != "ytdlp" && handler != "media" && handler != "torrent") return nullptr;
#ifndef FDL_HAVE_TORRENT
    if (handler == "torrent") return nullptr;
#endif
    auto*& job = jobs_[row.rec.id];
    if (!job) {
        DownloadRequest req = row.rec.request;
        req.id = row.rec.id;
        if (handler == "torrent") {
#ifdef FDL_HAVE_TORRENT
            QString dir = QString::fromStdString(req.dir.empty() ? settings_.downloadDir : req.dir);
            job = new TorrentJob(req, dir, this);
#endif
        } else if (handler == "media") {
            job = new MediaJob(req, *engine_, *resolver_, settings_, this);
        } else {
            QString dir = QString::fromStdString(req.dir.empty() ? settings_.dirFor("video.mp4").string() : req.dir);
            job = new YtdlpJob(req, dir, settings_.speedLimit, {QStringLiteral("-N"), QString::number(settings_.connections)}, this);
        }
        connect(job, &ExternalJob::updated, this, &Service::onEngineEvent);
    }
    return job;
}

void Service::pause(DownloadId id) {
    auto it = rows_.find(id);
    if (it == rows_.end()) return;
    if (ExternalJob* job = externalJob(it->second)) job->stop();
    else engine_->pause(id);
}

void Service::resume(DownloadId id) {
    auto it = rows_.find(id);
    if (it == rows_.end() || it->second.info.state == State::Completed) return;
    if (ExternalJob* job = externalJob(it->second)) job->start();
    else engine_->resume(id);
}

bool Service::busy() const {
    if (!asks_.empty()) return true;
    for (const auto& [id, r] : rows_) {
        switch (r.info.state) {
        case State::Queued: case State::Probing: case State::Downloading: case State::Extracting: return true;
        default: break;
        }
    }
    return false;
}

// Start a failed download over: everything the earlier attempt left (partial data, resume
// information, fragments, the half-joined file) is deleted, then it runs fresh from its request.
void Service::restart(DownloadId id) {
    auto it = rows_.find(id);
    if (it == rows_.end() || it->second.info.state == State::Completed) return;
    Row& r = it->second;
    std::error_code ec;
    if (!r.rec.request.handler.empty()) {
        if (auto j = jobs_.find(id); j != jobs_.end()) {
            j->second->remove(true);
            delete j->second;
            jobs_.erase(j);
        }
        // The job was dropped: a fresh one is made by resume(), with no memory of the old attempt.
        r.rec.request.fileName.clear();
    } else {
        engine_->remove(id, true);
        std::filesystem::path final = !r.rec.path.empty() ? std::filesystem::path(r.rec.path)
                                                          : std::filesystem::path(r.rec.request.dir) / r.rec.request.fileName;
        if (!final.empty() && !final.filename().empty()) {
            for (const char* suffix : {".part", ".fdl.json"}) std::filesystem::remove(final.string() + suffix, ec);
            std::filesystem::remove_all(final.string() + ".fdlfrags", ec);
        }
        r.rec.request.startPaused = false;
        engine_->add(r.rec.request);
    }
    r.rec.error.clear();
    r.rec.downloaded = 0;
    r.info.error.clear();
    r.info.downloaded = 0;
    r.info.speed = 0;
    r.info.state = State::Queued;
    r.rec.state = State::Queued;
    persist(r);
    emit rowChanged(id);
    if (!r.rec.request.handler.empty()) resume(id);
}

void Service::remove(DownloadId id, bool deleteFiles) {
    auto it = rows_.find(id);
    if (it == rows_.end()) return;
    Row& r = it->second;
    if (deleteFiles && r.rec.state == State::Completed && !r.rec.path.empty()) {
        // Not in the engine any more. A multi-file torrent is a folder.
        if (QFileInfo(QString::fromStdString(r.rec.path)).isDir() && r.rec.request.handler == "torrent")
            QDir(QString::fromStdString(r.rec.path)).removeRecursively();
        else QFile::remove(QString::fromStdString(r.rec.path));
    }
    if (!r.rec.request.handler.empty()) {
        if (auto j = jobs_.find(id); j != jobs_.end()) {
            j->second->remove(deleteFiles);
            delete j->second;
            jobs_.erase(j);
        }
    } else {
        engine_->remove(id, deleteFiles);
    }
    store_->remove(id);
    lastSent_.erase(id);
    rows_.erase(it);
    emit rowRemoved(id);
}

// ---- asking a person -----------------------------------------------------------------------

void Service::askUser(json question, std::function<void(const json&)> cont) {
    const std::int64_t id = nextAsk_++;
    question["askId"] = id;
    asks_[id] = question;
    askHandlers_[id] = std::move(cont);
    emit ask(question);
}

void Service::answer(std::int64_t askId, const json& answer) {
    auto h = askHandlers_.find(askId);
    if (h == askHandlers_.end()) return;
    auto cont = std::move(h->second);
    askHandlers_.erase(h);
    asks_.erase(askId);
    cont(answer);
}

// ---- updates ---------------------------------------------------------------------------------

#ifndef FDL_UPDATE_REPO
#define FDL_UPDATE_REPO "MPiras55/fdl"
#endif
#ifndef FDL_UPDATE_PUBKEY
#define FDL_UPDATE_PUBKEY ""  // no release key built in: updates are announced, never installed
#endif

void Service::setupUpdater() {
    Updater::Config cfg;
    cfg.apiUrl = QStringLiteral("https://api.github.com/repos/" FDL_UPDATE_REPO "/releases/latest");
    cfg.currentVersion = QString::fromLatin1(fdl::kVersion);
    cfg.publicKeyHex = QStringLiteral(FDL_UPDATE_PUBKEY);
    cfg.platform = QString::fromStdString(update::platformTag());
    cfg.workDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/updates");
    cfg.installPrefix = Updater::installPrefixForRunningBinary();
    updater_ = new Updater(std::move(cfg), this);
    connect(updater_, &Updater::changed, this, [this] {
        const json s = updater_->status();
        emit updateChanged(s);
        const std::string phase = s.value("phase", std::string{});
        if (phase == "uptodate" || phase == "available") store_->setSetting("lastUpdateCheck", std::to_string(QDateTime::currentSecsSinceEpoch()));
        if (phase == "available" && autoChecked_) {
            autoChecked_ = false;
            const std::string version = s.value("version", std::string{});
            if (store_->setting("updateNotified").value_or("") != version) {  // once per version
                store_->setSetting("updateNotified", version);
                emit notice(tr("fdl %1 is available").arg(QString::fromStdString(version)), tr("Open fdl to install the update."), false);
            }
        } else if (phase != "checking") {
            autoChecked_ = false;
        }
    });
    // Look a little after start-up (not while everything else is starting), then at most once a day.
    QTimer::singleShot(45000, this, &Service::maybeCheckForUpdates);
}

json Service::updateStatus() const { return updater_->status(); }

void Service::maybeCheckForUpdates() {
    if (!settings_.checkForUpdates) return;
    const std::int64_t last = std::strtoll(store_->setting("lastUpdateCheck").value_or("0").c_str(), nullptr, 10);
    if (QDateTime::currentSecsSinceEpoch() - last < 20 * 3600) return;
    autoChecked_ = true;
    updater_->check();
}

// ---- adding downloads ----------------------------------------------------------------------

// One request from outside. The reply comes at once for most; "formats" waits for yt-dlp.
void Service::handle(const json& msg, Reply reply) {
    const std::string type = str(msg, "type");
    if (type == "show") {
        emit showWindow(msg.value("id", static_cast<std::int64_t>(0)));
        return reply({{"ok", true}});
    }
    if (type == "update") {  // {"action": "status" | "check" | "install"}
        const std::string action = str(msg, "action");
        if (action == "check") updater_->check();
        else if (action == "install") updater_->install();
        return reply({{"ok", true}, {"update", updater_->status()}});
    }
    if (type == "smart") {  // the extension's switch
        if (msg.contains("value") && msg["value"].is_boolean()) setSmart(msg["value"].get<bool>());
        return reply({{"ok", true}, {"value", settings_.smartDownloads}});
    }
    if (type == "prefetch") {
        // The browser saw a video: look its formats up now, so the menu opens at once.
        resolver_->prefetch(QString::fromStdString(str(msg, "url")), sessionOf(msg));
        return reply({{"ok", true}});
    }
    if (type == "formats") {
        // Slow (yt-dlp) unless prefetched.
        resolver_->resolve(QString::fromStdString(str(msg, "url")), sessionOf(msg),
                           [this, reply](const std::optional<MediaInfo>& info, const QString& err) {
                               reply(formatsReply(info, err.toStdString()));
                           });
        return;
    }
    if (type == "status") {  // the downloads, for the extension's panel
        auto list = json::array();
        double speed = 0;
        for (auto it = rows_.rbegin(); it != rows_.rend() && list.size() < 50; ++it) {
            const Row& r = it->second;
            if (r.info.state == State::Downloading) speed += r.info.speed;
            const std::string thumb = r.rec.request.handler == "media" ? parseData(r.rec.request.handlerData).value("thumbnail", std::string{}) : std::string{};
            list.push_back({{"id", r.rec.id}, {"name", r.info.fileName.empty() ? r.rec.request.fileName : r.info.fileName},
                            {"state", toString(r.info.state)}, {"size", r.info.size}, {"downloaded", r.info.downloaded},
                            {"speed", r.info.speed}, {"eta", r.info.eta}, {"error", explainError(r.info.error.empty() ? r.rec.error : r.info.error).text}, {"restart", explainError(r.info.error.empty() ? r.rec.error : r.info.error).restart},
                            {"dead", explainError(r.info.error.empty() ? r.rec.error : r.info.error).dead}, {"path", r.rec.path},
                            {"thumb", thumb}, {"kind", r.rec.request.handler.empty() ? "file" : r.rec.request.handler == "torrent" ? "torrent" : "video"}, {"finishedAt", r.rec.finishedAt}});
        }
        return reply({{"ok", true}, {"downloads", list}, {"speed", speed}, {"smart", settings_.smartDownloads}});
    }
    if (type == "open") {  // a finished file, or its folder
        auto it = rows_.find(msg.value("id", DownloadId{0}));
        if (it == rows_.end() || it->second.rec.path.empty()) return reply({{"ok", false}, {"error", "nothing to open"}});
        QFileInfo fi(QString::fromStdString(it->second.rec.path));
        if (!fi.exists() && !QFileInfo(fi.absolutePath()).isDir())
            return reply({{"ok", false}, {"error", "The file is no longer there: it was moved or deleted."}});
        if (!fi.exists() && !msg.value("folder", false))
            return reply({{"ok", false}, {"error", "The file is no longer there: it was moved or deleted."}});
        // "folder": the file manager at the file, with it selected; else the file itself.
        if (msg.value("folder", false)) platform::showInFolder(fi.absoluteFilePath());
        else platform::openPath(fi.exists() ? fi.absoluteFilePath() : fi.absolutePath());
        return reply({{"ok", true}});
    }
    if (type == "restart") {  // from the window, after the person confirmed
        for (const auto& id : msg.value("ids", json::array()))
            if (id.is_number_integer()) restart(id.get<DownloadId>());
        return reply({{"ok", true}});
    }
    if (type == "pause" || type == "resume" || type == "remove") {
        for (const auto& id : msg.value("ids", json::array())) {
            if (!id.is_number_integer()) continue;
            if (type == "pause") pause(id.get<DownloadId>());
            else if (type == "resume") resume(id.get<DownloadId>());
            else remove(id.get<DownloadId>(), msg.value("deleteFiles", false));
        }
        return reply({{"ok", true}});
    }
    if (type == "addConfirmed") {  // from the window's own Add dialog
        try {
            json a = msg;
            a["accepted"] = true;
            completeFile(a);
        } catch (const std::exception&) {
            return reply({{"ok", false}, {"error", "bad request"}});
        }
        return reply({{"ok", true}});
    }
    if (type == "add") {
        const std::string handler = str(msg, "handler");
#ifndef FDL_HAVE_TORRENT
        if (handler == "torrent" || fdl::isTorrentAddress(str(msg, "url")))
            return reply({{"ok", false}, {"error", "this build of fdl has no BitTorrent support (libtorrent was missing when it was built)"}});
#endif
        if ((handler == "ytdlp" || handler == "media") && YtdlpJob::executable().isEmpty())
            return reply({{"ok", false}, {"error", "yt-dlp is not installed; fdl needs it for streaming players"}});
        if (str(msg, "url").empty()) return reply({{"ok", false}, {"error", "no url"}});
        reply({{"ok", true}});
        // Defer: a decision may raise a question, and the reply is already out.
        QTimer::singleShot(0, this, [this, msg] { add(msg); });
        return;
    }
    reply({{"ok", false}, {"error", "unknown message type"}});
}

// Builds the request out of a browser/script message and submits it.
void Service::add(const json& msg) {
    if (str(msg, "handler") == "media" && isPlaylistUrl(str(msg, "url"))) return addPlaylist(msg);
    DownloadRequest r;
    r.url = str(msg, "url");
    r.dir = str(msg, "dir");  // a sender that names the folder (a playlist's own)
    r.referrer = str(msg, "referrer");
    // Normal downloads: "a=b; c=d". Media pages: the browser's cookie list for yt-dlp.
    const json cookies = msg.contains("cookies") ? msg["cookies"] : json();
    if (cookies.is_string()) r.cookies = cookies.get<std::string>();
    r.userAgent = str(msg, "userAgent");
    r.fileName = sanitizeFileName(str(msg, "fileName"));
    const std::string handler = str(msg, "handler");
    r.handler = handler == "ytdlp" || handler == "media" || handler == "torrent" ? handler : "";
    if (r.handler.empty() && isTorrentAddress(r.url)) r.handler = "torrent";  // a magnet link or .torrent, however it arrived
    if (r.handler == "torrent" && r.dir.empty()) r.dir = settings_.downloadDir;
    if (r.handler == "media") {
        // The extension doesn't pick a quality or tracks: the app decides (see configureMedia).
        // `site` identifies where the video is from, for what fdl has learned about it.
        std::string page = str(msg, "pageUrl");
        if (page.empty()) page = r.referrer;
        if (page.empty()) page = r.url;
        std::string format = msg.contains("format") && msg["format"].is_string() ? msg["format"].get<std::string>() : "auto";
        json data{{"format", format}, {"title", str(msg, "title")}, {"site", Habits::siteKey(page)}, {"pageUrl", page},
                  {"cookies", cookies.is_array() ? cookies : json::array()}};
        // A sender that names the format (scripts, the CLI) has decided: no questions, no learning.
        if (!format.empty() && format != "auto") {
            data["explicit"] = true;
            for (const char* key : {"audio", "subs", "subFormat"})
                if (msg.contains(key)) data[key] = msg[key];
            if (msg.contains("subs") && msg["subs"].is_array()) {
                std::vector<std::string> langs;
                for (const auto& l : msg["subs"])
                    if (l.is_string()) langs.push_back(l.get<std::string>());
                rememberSubtitleChoice(langs, msg.value("subFormat", std::string{"vtt"}));
            }
        }
        r.handlerData = data.dump();
    }
    for (const auto& h : msg.value("headers", json::array()))
        if (h.is_string()) r.headers.push_back(h.get<std::string>());
    if (r.url.empty()) return;
    submit(r, {msg.value("silent", false), false, str(msg, "source") == "browser"});
}

// ---- playlists -----------------------------------------------------------------------------
// A playlist page is listed (titles only: `--flat-playlist` is quick), the person picks the
// videos and one quality, and each becomes a download of its own. Separate downloads are what
// isolates failures: a private or deleted video fails by itself, the others carry on, and
// each one has its own status and progress in the list.

void Service::addPlaylist(const json& msg) {
    const json cookies = msg.contains("cookies") ? msg["cookies"] : json();
    MediaContext ctx{str(msg, "referrer"), str(msg, "userAgent"), cookies.is_array() ? cookies.dump() : std::string{}};
    const std::string url = str(msg, "url");
    emit notice(tr("Reading the playlist"), tr("fdl is listing its videos…"), false);
    QPointer<Service> self(this);
    QThreadPool::globalInstance()->start([self, msg, url, ctx] {
        auto result = runPlaylistLookup(findYtdlp(), url, ctx);
        QMetaObject::invokeMethod(
            qApp, [self, msg, result = std::move(result)] {
                if (self) self->onPlaylist(msg, result);
            },
            Qt::QueuedConnection);
    });
}

void Service::onPlaylist(const json& msg, const PlaylistResult& r) {
    if (!r.info) {
        emit notice(tr("Cannot read the playlist"), QString::fromStdString(r.error), true);
        return;
    }
    json entries = json::array();
    for (const auto& e : r.info->entries)
        entries.push_back({{"id", e.id}, {"title", e.title}, {"url", e.url}, {"duration", e.duration}, {"available", e.available}});
    json q{{"kind", "playlist"}, {"title", r.info->title}, {"entries", entries}};
    askUser(std::move(q), [this, msg, info = *r.info](const json& a) {
        if (!a.value("accepted", false)) return;
        const std::string option = a.value("option", std::string{"best"});
        const bool audio = option.starts_with("a-");
        std::filesystem::path dir = a.value("dirChanged", false) ? std::filesystem::path(a.value("dir", std::string{}))
                                                    : settings_.dirFor(audio ? "playlist.mp3" : "playlist.mp4");
        const std::string folder = sanitizeFileName(info.title);
        if (!folder.empty() && a.value("subfolder", true)) dir /= folder;
        int queued = 0;
        for (const auto& i : a.value("selected", std::vector<int>{})) {
            if (i < 0 || static_cast<std::size_t>(i) >= info.entries.size() || !info.entries[static_cast<std::size_t>(i)].available) continue;
            const auto& e = info.entries[static_cast<std::size_t>(i)];
            json one = msg;
            one["url"] = e.url;
            one["pageUrl"] = e.url;
            one["format"] = option;  // named by the person: no more questions per video
            one["title"] = e.title;
            one["dir"] = dir.string();
            one["source"] = "playlist";
            add(one);
            ++queued;
        }
        if (queued) emit notice(tr("Playlist queued"), tr("%n video(s) added to the list", "", queued), false);
    });
}

// Decides how a download starts: by itself when smart downloads know what to do, else by
// asking in one dialog. Then it is added.
void Service::submit(DownloadRequest req, Submit how) {
    const bool external = !req.handler.empty();
    if (req.handler == "ytdlp") {
        req.dir = settings_.dirFor("video.mp4").string();  // the Video category folder
    } else if (external) {
        // media: the job picks Video/Music once it knows the format
        if (req.handler == "media" && !how.mediaPrepared) return prepareMedia(req, how);
    } else if (!how.silent) {
        // Smart downloads: a click in the browser is the whole interaction. The folder is
        // what you chose last time for this kind of file from this site, else the default.
        const std::string key = Habits::fileKey(req.url);
        const Verdict verdict = habits_.judge({key});
        if (settings_.smartDownloads && (how.browser || verdict.confident)) {
            req.dir = verdict.known ? verdict.choice.dir : std::string{};  // "" = the default folder of its category
            emit notice(tr("Download started"), QString::fromStdString(fileNameFromUrl(req.url)), false);
        } else {
            json q{{"kind", "file"}, {"request", req}, {"preferredDir", verdict.known ? verdict.choice.dir : std::string{}}};
            askUser(std::move(q), [this](const json& a) { completeFile(a); });
            return;
        }
    }
    finalize(req, true);
}

// The window's answer to a "file" question, or a download confirmed in its Add dialog:
// {"accepted":bool, "request":{...}, "startNow":bool, "dirChanged":bool, "renamed":bool}.
void Service::completeFile(const json& a) {
    if (!a.value("accepted", false)) return;
    DownloadRequest chosen = a.at("request").get<DownloadRequest>();
    if (chosen.handler.empty() && isTorrentAddress(chosen.url)) {  // pasted into the Add dialog
        chosen.handler = "torrent";
        if (chosen.dir.empty()) chosen.dir = settings_.downloadDir;
    }
    Choice c;
    c.dir = a.value("dirChanged", false) ? chosen.dir : std::string{};
    c.renamed = a.value("renamed", false);
    c.at = nowSecs();
    habits_.record(Habits::fileKey(chosen.url), c);
    saveHabits();
    finalize(chosen, a.value("startNow", true));
}

void Service::finalize(DownloadRequest req, bool start) {
    DownloadRecord rec;
    rec.id = std::max<DownloadId>(store_->nextId(), rows_.empty() ? 1 : rows_.rbegin()->first + 1);
    req.id = rec.id;
    req.startPaused = !start;
    rec.request = req;
    rec.state = start ? State::Queued : State::Paused;
    rec.addedAt = nowSecs();
    if (!req.fileName.empty())
        if (const Category* c = settings_.categoryFor(req.fileName)) rec.category = c->name;
    Row row;
    row.rec = rec;
    row.info.id = rec.id;
    row.info.url = req.url;
    row.info.fileName = req.fileName;
    row.info.state = rec.state;
    persist(row);
    rows_[rec.id] = std::move(row);
    emit rowChanged(rec.id);
    if (!req.handler.empty()) {
        resume(rec.id);
        return;
    }
    engine_->add(req);
}

// ---- videos --------------------------------------------------------------------------------

// Before a video page becomes a download (the lookup is normally cached from the
// extension's format menu, so this is instant):
//  * if it is a download already in the list that didn't finish - typically because the
//    site's links expired - that one continues with the fresh links instead;
//  * else, decide the quality, audio language and subtitles.
void Service::prepareMedia(const DownloadRequest& req, Submit how) {
    json data = parseData(req.handlerData);
    MediaResolver::Context ctx{req.referrer, req.userAgent,
                               data.contains("cookies") && data["cookies"].is_array() ? data["cookies"].dump() : std::string{}};
    QPointer<Service> self(this);
    resolver_->resolve(QString::fromStdString(req.url), ctx,
                       [self, prefill = req, data, how](const std::optional<MediaInfo>& info, const QString&) {
                           if (!self) return;
                           if (info) {
                               auto target = MediaJob::plannedPath(*info, prefill, self->settings_);
                               for (const auto& [id, r] : self->rows_) {
                                   bool same = !target.empty() && r.rec.request.handler == "media" && r.rec.state != State::Completed &&
                                               (r.rec.path == target.string() ||
                                                std::filesystem::path(r.rec.request.dir) / r.rec.request.fileName == target);
                                   if (same) return self->continueMedia(id, prefill);
                               }
                               return self->configureMedia(*info, prefill, data, how);
                           }
                           Submit again = how;
                           again.mediaPrepared = true;
                           self->submit(prefill, again);  // no lookup: the job reports the error itself
                       });
}

void Service::configureMedia(const MediaInfo& info, DownloadRequest req, json data, Submit how) {
    if (data.value("explicit", false)) {  // chosen by the sender
        data.erase("explicit");
        req.handlerData = data.dump();
        how.mediaPrepared = true;
        return submit(req, how);
    }
    const std::string site = data.value("site", std::string{});
    if (!info.thumbnail.empty()) data["thumbnail"] = info.thumbnail;  // for the browser panel's list
    const Verdict verdict = habits_.judge({site});
    const auto options = mediaOptions(info);
    const auto tracks = audioTracks(info);
    auto hasAudio = [&](const std::string& lang) {
        return std::any_of(tracks.begin(), tracks.end(), [&](const AudioTrack& t) { return t.language == lang; });
    };
    auto offeredSubs = [&](const std::vector<std::string>& wanted) {
        std::vector<std::string> out;
        for (const auto& l : wanted)
            for (const auto& st : info.subtitles)
                if (sameLanguageTrack(l, st.language)) {
                    out.push_back(st.language);
                    break;
                }
        return out;
    };

    const std::string remembered = verdict.known ? resolveOption(options, verdict.choice.format) : std::string{};
    // From the browser a single click is all: what was chosen last time for the site, else the defaults.
    const bool automatic = settings_.smartDownloads && !how.silent && (how.browser || (verdict.confident && !remembered.empty()));
    std::string title = data.value("title", std::string{});

    if (automatic || how.silent) {
        Choice chosen;
        if (verdict.known) chosen = verdict.choice;
        chosen.format = remembered.empty() ? "best" : remembered;
        if (!hasAudio(chosen.audio)) chosen.audio.clear();
        if (!verdict.known) {  // nothing learned yet: last used subtitles, as before
            chosen.subs = settings_.subtitleLanguages;
            chosen.subFormat = settings_.subtitleFormat;
        }
        chosen.subs = offeredSubs(chosen.subs);
        chosen.renamed = false;
        if (automatic) emit notice(tr("Download started"), QString::fromStdString(title.empty() ? info.title : title), false);
        return finishMedia(std::move(req), std::move(data), std::move(chosen), std::move(title), site, how);
    }

    json q{{"kind", "media"},
           {"request", req},
           {"info", mediaInfoToJson(info)},
           {"title", title.empty() ? info.title : title},
           {"preselected", verdict.known ? json(verdict.choice) : json(Choice{})},
           {"subs", verdict.known ? verdict.choice.subs : settings_.subtitleLanguages},
           {"subFormat", verdict.known && !verdict.choice.subFormat.empty() ? verdict.choice.subFormat : settings_.subtitleFormat},
           {"remembered", remembered}};
    askUser(std::move(q), [this, info, req, data, site, how, title](const json& a) mutable {
        if (!a.value("accepted", false)) return;
        Choice chosen;
        chosen.format = a.value("option", std::string{"best"});
        chosen.audio = a.value("audio", std::string{});
        chosen.subs = a.value("subs", std::vector<std::string>{});
        chosen.subFormat = a.value("subFormat", std::string{});
        chosen.dir = a.value("dirChanged", false) ? a.value("dir", std::string{}) : std::string{};
        chosen.renamed = a.value("renamed", false);
        if (chosen.renamed) title = a.value("title", title);
        if (!info.subtitles.empty()) rememberSubtitleChoice(chosen.subs, chosen.subFormat);
        finishMedia(std::move(req), std::move(data), std::move(chosen), std::move(title), site, how);
    });
}

void Service::finishMedia(DownloadRequest req, json data, Choice chosen, std::string title, const std::string& site, Submit how) {
    chosen.at = nowSecs();
    if (!how.silent) {
        habits_.record(site, chosen);
        saveHabits();
    }
    data["format"] = chosen.format;
    data["audio"] = chosen.audio;
    data["subs"] = chosen.subs;
    data["subFormat"] = chosen.subFormat.empty() ? "vtt" : chosen.subFormat;
    if (!title.empty()) data["title"] = title;
    req.handlerData = data.dump();
    if (!chosen.dir.empty()) req.dir = chosen.dir;
    how.mediaPrepared = true;
    submit(std::move(req), how);
}

// The same video again (fresh links from the browser): continue the unfinished download,
// with the newest choices (quality, audio, subtitles) and the new links and cookies.
void Service::continueMedia(DownloadId id, const DownloadRequest& fresh) {
    auto it = rows_.find(id);
    if (it == rows_.end()) return;
    Row& r = it->second;
    if (auto j = jobs_.find(id); j != jobs_.end()) {  // its stream URLs are the expired ones
        j->second->remove(false);
        delete j->second;
        jobs_.erase(j);
    }
    json merged = parseData(r.rec.request.handlerData);
    const json now = parseData(fresh.handlerData);  // (a temporary here would die before the loop)
    for (const auto& [k, v] : now.items()) merged[k] = v;
    r.rec.request.url = fresh.url;
    r.rec.request.referrer = fresh.referrer;
    r.rec.request.userAgent = fresh.userAgent;
    r.rec.request.handlerData = merged.dump();
    r.rec.error.clear();
    persist(r);
    emit notice(tr("Continuing with fresh links"), QString::fromStdString(r.info.fileName), false);
    resume(id);
}

json Service::formatsReply(const std::optional<MediaInfo>& info, const std::string& error) const {
    if (!info) return {{"ok", false}, {"error", error}};
    auto options = json::array();
    for (const auto& o : mediaOptions(*info))
        options.push_back({{"id", o.id}, {"label", o.label}, {"kind", o.kind}, {"size", double(o.size)}});
    // Audio languages (only when there's a choice) and subtitles, preselected like the
    // window's dialog would; the menu sends its choice back with "add".
    auto audio = json::array(), subs = json::array();
    auto tracks = audioTracks(*info);
    std::string preferred = preferredAudioLanguage(tracks);
    for (std::size_t k = 0; tracks.size() > 1 && k < tracks.size(); ++k)
        audio.push_back({{"id", tracks[k].language},
                         {"label", languageName(tracks[k].language, tracks[k].note).toStdString()},
                         {"selected", preferred.empty() ? k == 0 : tracks[k].language == preferred}});
    for (const auto& st : info->subtitles) {
        bool remembered = std::any_of(settings_.subtitleLanguages.begin(), settings_.subtitleLanguages.end(),
                                      [&](const std::string& l) { return sameLanguageTrack(l, st.language); });
        subs.push_back({{"id", st.language},
                        {"label", st.name.empty() ? languageName(st.language).toStdString() : st.name},
                        {"selected", remembered}});
    }
    return {{"ok", true}, {"title", info->title}, {"duration", info->duration}, {"options", options},
            {"audio", audio}, {"subtitles", subs}, {"subtitleFormat", settings_.subtitleFormat}};
}

}  // namespace fdl

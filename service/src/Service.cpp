#include "fdl/service/Service.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <cstdlib>
#include <nlohmann/json.hpp>

#include "fdl/net/Url.hpp"
#include "fdl/service/Protocol.hpp"
#include "fdl/service/media/Languages.hpp"
#include "fdl/service/media/MediaJob.hpp"
#include "fdl/service/media/MediaResolver.hpp"
#include "fdl/service/media/YtdlpJob.hpp"
#include "fdl/service/platform/Notify.hpp"

namespace fdl {

using nlohmann::json;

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

void Service::applySettings() { engine_->setSettings(settings_); }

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
    emit rowChanged(info.id);
    std::string error = info.state == State::Failed ? info.error : std::string{};
    if (info.state == before && info.path == pathBefore && error == r.rec.error) return;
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
    if (handler != "ytdlp" && handler != "media") return nullptr;
    auto*& job = jobs_[row.rec.id];
    if (!job) {
        DownloadRequest req = row.rec.request;
        req.id = row.rec.id;
        if (handler == "media") {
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

void Service::remove(DownloadId id, bool deleteFiles) {
    auto it = rows_.find(id);
    if (it == rows_.end()) return;
    Row& r = it->second;
    if (deleteFiles && r.rec.state == State::Completed && !r.rec.path.empty())
        QFile::remove(QString::fromStdString(r.rec.path));  // not in the engine any more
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

// ---- adding downloads ----------------------------------------------------------------------

// One request from outside. The reply comes at once for most; "formats" waits for yt-dlp.
void Service::handle(const json& msg, Reply reply) {
    const std::string type = str(msg, "type");
    if (type == "show") {
        emit showWindow();
        return reply({{"ok", true}});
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
            list.push_back({{"id", r.rec.id}, {"name", r.info.fileName.empty() ? r.rec.request.fileName : r.info.fileName},
                            {"state", toString(r.info.state)}, {"size", r.info.size}, {"downloaded", r.info.downloaded},
                            {"speed", r.info.speed}, {"eta", r.info.eta}, {"error", r.rec.error}, {"path", r.rec.path}});
        }
        return reply({{"ok", true}, {"downloads", list}, {"speed", speed}, {"smart", settings_.smartDownloads}});
    }
    if (type == "open") {  // a finished file, or its folder
        auto it = rows_.find(msg.value("id", DownloadId{0}));
        if (it == rows_.end() || it->second.rec.path.empty()) return reply({{"ok", false}, {"error", "nothing to open"}});
        QFileInfo fi(QString::fromStdString(it->second.rec.path));
        platform::openPath(msg.value("folder", false) || !fi.exists() ? fi.absolutePath() : fi.absoluteFilePath());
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
    DownloadRequest r;
    r.url = str(msg, "url");
    r.referrer = str(msg, "referrer");
    // Normal downloads: "a=b; c=d". Media pages: the browser's cookie list for yt-dlp.
    const json cookies = msg.contains("cookies") ? msg["cookies"] : json();
    if (cookies.is_string()) r.cookies = cookies.get<std::string>();
    r.userAgent = str(msg, "userAgent");
    r.fileName = sanitizeFileName(str(msg, "fileName"));
    const std::string handler = str(msg, "handler");
    r.handler = handler == "ytdlp" || handler == "media" ? handler : "";
    if (r.handler == "media") {
        // The extension doesn't pick a quality or tracks: the app decides (see configureMedia).
        // `site` identifies where the video is from, for what fdl has learned about it.
        std::string page = str(msg, "pageUrl");
        if (page.empty()) page = r.referrer;
        if (page.empty()) page = r.url;
        std::string format = msg.contains("format") && msg["format"].is_string() ? msg["format"].get<std::string>() : "auto";
        json data{{"format", format}, {"title", str(msg, "title")}, {"site", Habits::siteKey(page)},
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

#pragma once
// The application without windows: it owns the engine, the database, the media jobs and the
// smart-download decisions. fdl-daemon runs it; the window and the browser host are its
// clients (see Server.hpp). Everything here runs on the Qt thread of the daemon.
//
// Where a decision needs a person (a download it has no habit for, the quality of a video),
// it raises ask(): a window shows the dialog and sends the answer back with answer().
#include "fdl/media/MediaLookup.hpp"
#include <QObject>
#include <QString>

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>

#include <nlohmann/json_fwd.hpp>

#include "fdl/engine/Engine.hpp"
#include "fdl/media/Media.hpp"
#include "fdl/model/Habits.hpp"
#include "fdl/service/Row.hpp"
#include "fdl/storage/Store.hpp"

namespace fdl {

// A magnet link, or an address of a .torrent file.
bool isTorrentAddress(const std::string& url);

class ExternalJob;
class MediaResolver;
class Updater;

class Service : public QObject {
    Q_OBJECT
public:
    using Reply = std::function<void(const nlohmann::json&)>;

    explicit Service(std::unique_ptr<Store> store, QObject* parent = nullptr);
    ~Service() override;

    // One request from the browser host, a script or the window ("add", "formats",
    // "prefetch", "smart", "status", "pause", ...). `reply` is called once, maybe later.
    void handle(const nlohmann::json& msg, Reply reply);

    const Settings& settings() const { return settings_; }
    const std::map<DownloadId, Row>& rows() const { return rows_; }
    const Habits& habits() const { return habits_; }
    nlohmann::json updateStatus() const;

    void setSettings(Settings s, bool forgetHabits);
    void setSmart(bool on);
    void pause(DownloadId id);
    void resume(DownloadId id);
    void restart(DownloadId id);
    bool busy() const;  // anything running, waiting to run, or waiting for an answer  // delete what a failed attempt left and start fresh
    void remove(DownloadId id, bool deleteFiles);

    // A window's answer to ask() number `askId`.
    void answer(std::int64_t askId, const nlohmann::json& answer);
    // Questions raised and not answered yet (a window that connects later gets them).
    const std::map<std::int64_t, nlohmann::json>& pendingAsks() const { return asks_; }

signals:
    void rowChanged(fdl::DownloadId id);
    void rowRemoved(fdl::DownloadId id);
    void settingsChanged();
    // A question for a person; the json has "askId" and "kind" ("file" | "media").
    void ask(const nlohmann::json& question);
    void updateChanged(const nlohmann::json& status);  // the self-updater moved (see Updater::status())
    void showWindow(qint64 id = 0);  // id: select that download too
    // Something worth telling (download complete/failed, started automatically).
    void notice(const QString& title, const QString& text, bool warning);

private:
    struct Submit {
        bool silent = false;
        bool mediaPrepared = false;
        bool browser = false;
    };

    void add(const nlohmann::json& msg);
    void addPlaylist(const nlohmann::json& msg);                       // a playlist page: ask which videos
    void onPlaylist(const nlohmann::json& msg, const PlaylistResult& r);
    void submit(DownloadRequest req, Submit how);
    void completeFile(const nlohmann::json& answer);
    void finalize(DownloadRequest req, bool start);
    void prepareMedia(const DownloadRequest& req, Submit how);
    void configureMedia(const MediaInfo& info, DownloadRequest req, nlohmann::json data, Submit how);
    void finishMedia(DownloadRequest req, nlohmann::json data, Choice chosen, std::string title, const std::string& site, Submit how);
    void continueMedia(DownloadId id, const DownloadRequest& fresh);
    nlohmann::json formatsReply(const std::optional<MediaInfo>& info, const std::string& error) const;
    void askUser(nlohmann::json question, std::function<void(const nlohmann::json&)> cont);

    void onEngineEvent(const DownloadInfo& info);
    void persist(const Row& row);
    void saveSettings();
    void saveHabits();
    void applySettings();
    void rememberSubtitleChoice(const std::vector<std::string>& languages, const std::string& format);
    ExternalJob* externalJob(const Row& row);
    void setupUpdater();
    void maybeCheckForUpdates();

    std::unique_ptr<Store> store_;
    Settings settings_;
    Habits habits_;
    std::unique_ptr<Engine> engine_;
    MediaResolver* resolver_ = nullptr;
    Updater* updater_ = nullptr;
    bool autoChecked_ = false;  // the running check was ours (a notice is due), not a person's
    std::map<DownloadId, Row> rows_;
    std::map<DownloadId, ExternalJob*> jobs_;  // yt-dlp / media downloads
    // What each row last showed: progress goes out at the engine's pace (4/s), the speed and
    // time left only once a second, so the bar moves smoothly and the numbers stay readable.
    struct Pace {
        std::chrono::steady_clock::time_point sent{}, numbersAt{};
        double speed = 0, eta = -1;
    };
    std::map<DownloadId, Pace> lastSent_;
    std::map<std::int64_t, nlohmann::json> asks_;
    std::map<std::int64_t, std::function<void(const nlohmann::json&)>> askHandlers_;
    std::int64_t nextAsk_ = 1;
    int ticks_ = 0;
};

}  // namespace fdl

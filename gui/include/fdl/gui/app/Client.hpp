#pragma once
// The window's connection to fdl-daemon: it mirrors the daemon's download list and settings
// and sends it commands. The window keeps no engine and no database of its own.
#include <QByteArray>
#include <QLocalSocket>
#include <QObject>
#include <QString>

#include <map>
#include <vector>

#include <nlohmann/json.hpp>

#include "fdl/model/Settings.hpp"
#include "fdl/service/Row.hpp"

namespace fdl {

class Client : public QObject {
    Q_OBJECT
public:
    enum class Start { Connected, WindowOpen, Failed };

    explicit Client(QObject* parent = nullptr);

    // Connects (starting the daemon when it isn't running) and subscribes. With `single`, an
    // already open window is asked to show itself instead (WindowOpen). Blocks for a moment.
    Start start(bool single);

    // Sends one message on a connection of its own and waits for the reply (no window needed).
    static bool oneShot(const nlohmann::json& msg);

    void send(const nlohmann::json& msg);
    void pause(DownloadId id);
    void resume(DownloadId id);
    void restart(DownloadId id);
    void sendPresence(bool visible);
    void remove(DownloadId id, bool deleteFiles);
    void watch(const std::vector<DownloadId>& ids);  // whose segments and connections the open progress dialogs need
    void setSettings(const Settings& s, bool forgetHabits);
    void setSmart(bool on);
    void addUrl(const QString& url);
    void addConfirmed(const DownloadRequest& req, bool startNow, bool dirChanged, bool renamed);
    void answer(std::int64_t askId, const nlohmann::json& answer);
    void quitDaemon();
    void checkForUpdates();
    void installUpdate();

    // The picture as the daemon last told it (valid after start()). The window reads it once
    // when it is built, then calls ready(): from then on, events are emitted as they come.
    const std::map<DownloadId, Row>& rows() const { return rows_; }
    const Settings& settings() const { return settings_; }
    void ready();

signals:
    void snapshot(const std::vector<fdl::Row>& rows, const fdl::Settings& settings);
    void rowChanged(const fdl::Row& row);
    void rowRemoved(fdl::DownloadId id);
    void settingsChanged(const fdl::Settings& settings);
    void asked(const nlohmann::json& question);
    void byeReceived();  // the engine is quitting because it was idle
    void showRequested(fdl::DownloadId id);  // 0: just the window
    void notice(const QString& title, const QString& text, bool warning);
    void updateChanged(const nlohmann::json& status);  // {"phase": "available" | "downloading" | ..., "version": ...}
    void lost();  // the daemon went away

private:
    void readable();
    void handleLine(const QByteArray& line);
    void dispatchEvent(const nlohmann::json& j);
    bool connectToDaemon();

    QLocalSocket sock_;
    QByteArray buffer_;
    bool synced_ = false;  // the snapshot arrived
    bool refused_ = false;
    bool ready_ = false;
    std::map<DownloadId, Row> rows_;
    Settings settings_;
    std::vector<nlohmann::json> early_;  // questions and the like that came before ready()
};

}  // namespace fdl

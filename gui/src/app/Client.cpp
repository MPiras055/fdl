#include "fdl/gui/app/Client.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QThread>
#include <QTimer>

#include <nlohmann/json.hpp>

#include "fdl/service/Ipc.hpp"
#include "fdl/service/Protocol.hpp"

namespace fdl {

using nlohmann::json;

namespace {

QString daemonPath() {
    QString exe = qEnvironmentVariable("FDL_DAEMON");
    if (!exe.isEmpty()) return exe;
    const QString name = QStringLiteral("fdl-daemon") + QStringLiteral(FDL_EXE_SUFFIX);
    QString local = QDir(QCoreApplication::applicationDirPath()).filePath(name);
    return QFile::exists(local) ? local : name;  // else on PATH
}

// Connects `sock` to the daemon, starting the daemon when it isn't running.
bool connectSocket(QLocalSocket& sock) {
    sock.connectToServer(ipcServerName());
    if (sock.waitForConnected(500)) return true;
    if (!QProcess::startDetached(daemonPath(), {})) return false;
    for (int i = 0; i < 40; ++i) {  // up to ~10 s for the daemon to come up
        QThread::msleep(250);
        sock.connectToServer(ipcServerName());
        if (sock.waitForConnected(250)) return true;
    }
    return false;
}

}  // namespace

Client::Client(QObject* parent) : QObject(parent) {
    connect(&sock_, &QLocalSocket::readyRead, this, &Client::readable);
    connect(&sock_, &QLocalSocket::disconnected, this, [this] { emit lost(); });
}

bool Client::connectToDaemon() { return connectSocket(sock_); }

bool Client::oneShot(const json& msg) {
    QLocalSocket sock;
    if (!connectSocket(sock)) return false;
    std::string text = msg.dump(-1, ' ', false, json::error_handler_t::replace);
    text += '\n';
    sock.write(text.data(), static_cast<qint64>(text.size()));
    if (!sock.waitForBytesWritten(2000)) return false;
    sock.waitForReadyRead(2000);  // the reply: the daemon has taken it
    return true;
}

Client::Start Client::start(bool single) {
    if (!connectToDaemon()) return Start::Failed;
    send({{"type", "subscribe"}, {"single", single}, {"rid", 1}});
    // Wait for the verdict and the snapshot that follows it.
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    auto c1 = connect(this, &Client::snapshot, &loop, &QEventLoop::quit);
    auto c2 = connect(&sock_, &QLocalSocket::disconnected, &loop, &QEventLoop::quit);
    auto c3 = connect(this, &Client::showRequested, &loop, [&] {});  // (an early "show" is harmless)
    timeout.start(10000);
    if (!synced_ && !refused_) loop.exec();
    disconnect(c1);
    disconnect(c2);
    disconnect(c3);
    if (refused_) return Start::WindowOpen;
    return synced_ ? Start::Connected : Start::Failed;
}

void Client::send(const json& msg) {
    if (sock_.state() != QLocalSocket::ConnectedState) return;
    std::string text = msg.dump(-1, ' ', false, json::error_handler_t::replace);
    text += '\n';
    sock_.write(text.data(), static_cast<qint64>(text.size()));
}

void Client::readable() {
    buffer_ += sock_.readAll();
    for (int nl; (nl = buffer_.indexOf('\n')) >= 0;) {
        QByteArray line = buffer_.left(nl);
        buffer_.remove(0, nl + 1);
        handleLine(line);
    }
}

void Client::handleLine(const QByteArray& line) {
    auto j = json::parse(line.constData(), line.constData() + line.size(), nullptr, false);
    if (!j.is_object()) return;
    const std::string event = j.value("event", std::string{});
    if (event.empty()) {  // a reply: the only one we wait for is the subscription's
        if (j.value("rid", 0) == 1 && !j.value("ok", false) && j.value("already", false)) refused_ = true;
        if (refused_) sock_.disconnectFromServer();
        return;
    }
    try {
        if (event == "snapshot") {
            rows_.clear();
            std::vector<Row> rows;
            for (const auto& r : j.at("rows")) {
                rows.push_back(rowFromJson(r));
                rows_[rows.back().rec.id] = rows.back();
            }
            settings_ = j.at("settings").get<Settings>();
            synced_ = true;
            emit snapshot(rows, settings_);  // (start() waits for the first one)
        } else if (event == "row") {
            Row row = rowFromJson(j.at("row"));
            rows_[row.rec.id] = row;
            if (ready_) emit rowChanged(row);
        } else if (event == "removed") {
            rows_.erase(j.value("id", DownloadId{0}));
            if (ready_) emit rowRemoved(j.value("id", DownloadId{0}));
        } else if (event == "settings") {
            settings_ = j.at("settings").get<Settings>();
            if (ready_) emit settingsChanged(settings_);
        } else if (!ready_) {
            early_.push_back(j);  // asks, show, notice: for when the window exists
        } else {
            dispatchEvent(j);
        }
    } catch (const std::exception&) {
        // A malformed event is dropped; the next row event corrects the picture.
    }
}

void Client::dispatchEvent(const json& j) {
    const std::string event = j.value("event", std::string{});
    if (event == "ask") emit asked(j);
    else if (event == "bye") emit byeReceived();
    else if (event == "show") emit showRequested(j.value("id", DownloadId{0}));
    else if (event == "update") emit updateChanged(j.value("update", json::object()));
    else if (event == "notice")
        emit notice(QString::fromStdString(j.value("title", std::string{})), QString::fromStdString(j.value("text", std::string{})),
                    j.value("warning", false));
}

void Client::ready() {
    ready_ = true;
    auto early = std::move(early_);
    early_.clear();
    for (const auto& j : early) dispatchEvent(j);
}

void Client::pause(DownloadId id) { send({{"type", "pause"}, {"ids", json::array({id})}}); }
void Client::sendPresence(bool visible) { send({{"type", "presence"}, {"visible", visible}}); }
void Client::restart(DownloadId id) { send({{"type", "restart"}, {"ids", json::array({id})}}); }
void Client::resume(DownloadId id) { send({{"type", "resume"}, {"ids", json::array({id})}}); }
void Client::remove(DownloadId id, bool deleteFiles) {
    send({{"type", "remove"}, {"ids", json::array({id})}, {"deleteFiles", deleteFiles}});
}
void Client::watch(const std::vector<DownloadId>& ids) { send({{"type", "watch"}, {"ids", ids}}); }
void Client::setSettings(const Settings& s, bool forgetHabits) {
    send({{"type", "settings"}, {"settings", s}, {"forgetHabits", forgetHabits}});
}
void Client::setSmart(bool on) { send({{"type", "smart"}, {"value", on}}); }
void Client::addUrl(const QString& url) { send({{"type", "add"}, {"url", url.toStdString()}, {"source", "window"}}); }
void Client::addConfirmed(const DownloadRequest& req, bool startNow, bool dirChanged, bool renamed) {
    send({{"type", "addConfirmed"}, {"request", req}, {"startNow", startNow}, {"dirChanged", dirChanged}, {"renamed", renamed}});
}
void Client::answer(std::int64_t askId, const json& a) { send({{"type", "answer"}, {"askId", askId}, {"answer", a}}); }
void Client::checkForUpdates() { send({{"type", "update"}, {"action", "check"}}); }
void Client::installUpdate() { send({{"type", "update"}, {"action", "install"}}); }
void Client::quitDaemon() { send({{"type", "quit"}}); }

}  // namespace fdl

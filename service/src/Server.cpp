#include "fdl/service/Server.hpp"
#include "fdl/Version.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QLocalSocket>
#include <QProcess>
#include <QTimer>

#include <nlohmann/json.hpp>

#include "fdl/service/Ipc.hpp"
#include "fdl/service/Protocol.hpp"
#include "fdl/service/Service.hpp"
#include "fdl/service/platform/Notify.hpp"

namespace fdl {

using nlohmann::json;

Server::Server(Service& service, QObject* parent) : QObject(parent), service_(service), server_(this) {
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&server_, &QLocalServer::newConnection, this, &Server::accept);

    connect(&service_, &Service::rowChanged, this, &Server::sendRow);
    connect(&service_, &Service::rowRemoved, this, [this](DownloadId id) { broadcast({{"event", "removed"}, {"id", id}}); });
    connect(&service_, &Service::settingsChanged, this,
            [this] { broadcast({{"event", "settings"}, {"settings", service_.settings()}}); });
    connect(&service_, &Service::updateChanged, this, [this](const json& status) { broadcast({{"event", "update"}, {"update", status}}); });
    connect(&service_, &Service::ask, this, [this](const json& q) {
        json e = q;
        e["event"] = "ask";
        // The first window answers (a second one would show the same dialog twice).
        for (auto it = clients_.begin(); it != clients_.end(); ++it)
            if (it->subscribed && it->sock) return send(it->sock, e);
        launchWindow();  // delivered when the window subscribes
    });
    // With nothing to do and nobody looking, the engine exits after a while (the setting);
    // whatever is paused stays on disk, and the browser extension starts it again.
    idleTimer_ = new QTimer(this);
    connect(idleTimer_, &QTimer::timeout, this, &Server::checkIdle);
    idleTimer_->start(15000);
    connect(&service_, &Service::showWindow, this, [this](qint64 id) {
        showWindow(id, nullptr);
    });
    connect(&service_, &Service::notice, this, [this](const QString& title, const QString& text, bool warning) {
        if (subscribers() == 0) return platform::desktopNotify(title, text);
        broadcast({{"event", "notice"}, {"title", title.toStdString()}, {"text", text.toStdString()}, {"warning", warning}});
    });
}

void Server::checkIdle() {
    const int minutes = service_.settings().idleQuitMinutes;
    bool looked = showPending_;
    for (auto it = clients_.begin(); it != clients_.end(); ++it) looked = looked || (it->subscribed && it->visible);
    if (minutes <= 0 || looked || service_.busy()) {
        idleSince_ = 0;
        return;
    }
    const std::int64_t now = QDateTime::currentSecsSinceEpoch();
    if (idleSince_ == 0) idleSince_ = now;
    if (now - idleSince_ < std::int64_t(minutes) * 60) return;
    broadcast({{"event", "bye"}});  // tray helpers go with it
    QTimer::singleShot(300, qApp, &QCoreApplication::quit);
    idleTimer_->stop();
}

// The sockets are children of the server and die after our members: let go of them first,
// or their `disconnected` handlers would reach into a table that is already gone.
Server::~Server() {
    for (auto it = clients_.begin(); it != clients_.end(); ++it)
        if (it->sock) it->sock->disconnect(this);
}

bool Server::listen() {
    if (server_.listen(ipcServerName())) return true;
    // A socket file left by a crash, or a daemon that is running: tell them apart.
    QLocalSocket probe;
    probe.connectToServer(ipcServerName());
    if (probe.waitForConnected(500)) return false;
    QLocalServer::removeServer(ipcServerName());
    return server_.listen(ipcServerName());
}

void Server::accept() {
    while (QLocalSocket* sock = server_.nextPendingConnection()) {
        clients_[sock].sock = sock;
        connect(sock, &QLocalSocket::readyRead, this, [this, sock] { readable(sock); });
        connect(sock, &QLocalSocket::disconnected, this, [this, sock] {
            clients_.remove(sock);
            sock->deleteLater();
        });
    }
}

void Server::readable(QLocalSocket* sock) {
    auto it = clients_.find(sock);
    if (it == clients_.end()) return;
    it->buffer += sock->readAll();
    for (;;) {
        it = clients_.find(sock);  // a handler may have dropped the client
        if (it == clients_.end()) return;
        int nl = it->buffer.indexOf('\n');
        if (nl < 0) {
            if (it->buffer.size() > (8 << 20)) sock->disconnectFromServer();  // not a line-oriented peer
            return;
        }
        QByteArray line = it->buffer.left(nl);
        it->buffer.remove(0, nl + 1);
        auto msg = json::parse(line.constData(), line.constData() + line.size(), nullptr, false);
        if (msg.is_object()) dispatch(sock, msg);
    }
}

void Server::send(QLocalSocket* sock, const json& j) {
    if (!sock) return;
    std::string text = j.dump(-1, ' ', false, json::error_handler_t::replace);
    text += '\n';
    sock->write(text.data(), static_cast<qint64>(text.size()));
}

void Server::broadcast(const json& j) {
    for (auto it = clients_.begin(); it != clients_.end(); ++it)
        if (it->subscribed && it->sock) send(it->sock, j);
}

void Server::sendRow(DownloadId id) {
    auto row = service_.rows().find(id);
    if (row == service_.rows().end()) return;
    for (auto it = clients_.begin(); it != clients_.end(); ++it)
        if (it->subscribed && it->sock)
            send(it->sock, {{"event", "row"}, {"row", rowToJson(row->second, it->watching.count(id) > 0)}});
}

int Server::subscribers() const {
    int n = 0;
    for (auto it = clients_.begin(); it != clients_.end(); ++it) n += it->subscribed && it->sock;
    return n;
}

void Server::dispatch(QLocalSocket* sock, const json& msg) {
    const std::string type = msg.value("type", std::string{});
    const bool hasRid = msg.contains("rid");
    const json rid = hasRid ? msg["rid"] : json();
    Client& c = clients_[sock];
    auto reply = [this, guard = QPointer<QLocalSocket>(sock), rid, hasRid, always = !c.subscribed](json j) {
        if (!guard || (!hasRid && !always)) return;
        if (hasRid) j["rid"] = rid;
        send(guard, j);
    };

    if (type == "subscribe") {
        if (msg.value("single", false) && subscribers() > 0) {  // a window is open already: show it instead
            broadcast({{"event", "show"}});
            return reply({{"ok", false}, {"already", true}});
        }
        c.subscribed = true;
        reply({{"ok", true}});
        auto rows = json::array();
        for (const auto& [id, r] : service_.rows()) rows.push_back(rowToJson(r, false));
        send(sock, {{"event", "snapshot"}, {"rows", rows}, {"settings", service_.settings()}});
        if (const json u = service_.updateStatus(); u.value("phase", std::string{}) != "idle") send(sock, {{"event", "update"}, {"update", u}});
        if (showPending_) {  // somebody asked for the window while it was starting
            send(sock, {{"event", "show"}, {"id", showId_}});
            showPending_ = false;
            auto waiting = std::move(showReplies_);
            showReplies_.clear();
            for (auto& r : waiting) r({{"ok", true}});
        }
        for (const auto& [id, q] : service_.pendingAsks()) {
            json e = q;
            e["event"] = "ask";
            send(sock, e);
        }
        return;
    }
    if (type == "presence") {  // the window opened, closed, hid
        c.visible = msg.value("visible", false);
        return;
    }
    if (type == "watch") {  // the progress dialogs open in this window
        c.watching.clear();
        for (const auto& id : msg.value("ids", json::array()))
            if (id.is_number_integer()) c.watching.insert(id.get<DownloadId>());
        for (DownloadId id : std::set<DownloadId>(c.watching)) sendRow(id);
        return;
    }
    if (type == "settings") {
        try {
            service_.setSettings(msg.at("settings").get<Settings>(), msg.value("forgetHabits", false));
        } catch (const std::exception&) {
        }
        return reply({{"ok", true}});
    }
    if (type == "answer") {
        service_.answer(msg.value("askId", std::int64_t{0}), msg.value("answer", json::object()));
        return;
    }
    if (type == "quit") {
        reply({{"ok", true}});
        QTimer::singleShot(100, qApp, &QCoreApplication::quit);
        return;
    }
    if (type == "show") return showWindow(msg.value("id", std::int64_t{0}), reply);
    if (type == "ping") return reply({{"ok", true}, {"version", fdl::kVersion}, {"daemon", true}});
    service_.handle(msg, reply);
}

// Brings the window up on a download. With no window running one is started (visible), and
// the answer waits until it is on screen: the extension's popup stays open until then, and
// the selection isn't lost on the way.
void Server::showWindow(std::int64_t id, std::function<void(const json&)> reply) {
    if (subscribers() > 0) {
        broadcast({{"event", "show"}, {"id", id}});
        if (reply) reply({{"ok", true}});
        return;
    }
    showPending_ = true;
    showId_ = id;
    if (reply) showReplies_.push_back(reply);
    launching_ = false;  // a tray helper may be starting: this needs the window, not just the tray
    launchWindow(true);
    QTimer::singleShot(20000, this, [this] {
        if (!showPending_) return;
        showPending_ = false;
        auto waiting = std::move(showReplies_);
        showReplies_.clear();
        for (auto& r : waiting) r({{"ok", false}, {"error", "the fdl window did not start"}});
    });
}

// Starts the window (hidden: the dialog it was started for pops up by itself).
void Server::launchWindow(bool visible) {
    if (launching_) return;
    launching_ = true;
    QTimer::singleShot(10000, this, [this] { launching_ = false; });
    QString exe = qEnvironmentVariable("FDL_GUI");
    if (exe.isEmpty()) {
        const QString name = QStringLiteral("fdl-gui") + QStringLiteral(FDL_EXE_SUFFIX);
        QString local = QDir(QCoreApplication::applicationDirPath()).filePath(name);
        exe = QFile::exists(local) ? local : name;
    }
    if (visible) QProcess::startDetached(exe, {});
    else QProcess::startDetached(exe, {QStringLiteral("--tray")});
}

}  // namespace fdl

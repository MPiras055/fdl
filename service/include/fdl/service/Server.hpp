#pragma once
// The daemon's local socket. One JSON object per line, in both directions.
//
// Requests (from fdl-host, the CLI, scripts): {"type":"add"|"formats"|"prefetch"|"smart"|"show"|
// "status"|"pause"|"resume"|"remove"|"quit", ...}; the reply is one line {"ok":...}.
//
// A window connects with {"type":"subscribe"} and then receives events:
//   {"event":"snapshot","rows":[...],"settings":{...}}   once, right after subscribing
//   {"event":"row","row":{...}} / {"event":"removed","id":N} / {"event":"settings",...}
//   {"event":"ask",...} (a question to show) / {"event":"show"} / {"event":"notice",...}
// and sends commands ({"type":"watch","id":N}, "settings", "answer", "pause", ...). Messages
// that carry a "rid" are answered with the same "rid"; the others are not answered.
#include <QByteArray>
#include <QHash>
#include <QLocalServer>
#include <QObject>
#include <QPointer>

#include <set>

#include <nlohmann/json_fwd.hpp>

#include "fdl/model/Download.hpp"

class QLocalSocket;

namespace fdl {

class Service;

class Server : public QObject {
    Q_OBJECT
public:
    Server(Service& service, QObject* parent = nullptr);
    ~Server() override;

    // False when another daemon already owns the socket.
    bool listen();

private:
    struct Client {
        QPointer<QLocalSocket> sock;
        QByteArray buffer;
        bool subscribed = false;
        std::set<DownloadId> watching;  // downloads whose segments and connections it wants
    };

    void accept();
    void readable(QLocalSocket* sock);
    void dispatch(QLocalSocket* sock, const nlohmann::json& msg);
    void send(QLocalSocket* sock, const nlohmann::json& j);
    void broadcast(const nlohmann::json& j);
    void sendRow(DownloadId id);
    int subscribers() const;
    void launchWindow();

    Service& service_;
    QLocalServer server_;
    QHash<QLocalSocket*, Client> clients_;
    bool launching_ = false;
};

}  // namespace fdl

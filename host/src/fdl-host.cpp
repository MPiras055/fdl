// Native-messaging host: the browser extension talks to us over stdin/stdout
// (4-byte native-endian length + UTF-8 JSON); we forward requests to fdl-daemon over
// its QLocalSocket, starting the daemon first if it isn't running. No window is needed:
// the daemon opens one itself when it has to ask something.
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QThread>

#include <cstdint>
#include <cstdio>

#include "fdl/service/Ipc.hpp"
#include "fdl/Version.hpp"
#include "fdl/host/platform/Stdio.hpp"

namespace {

constexpr std::uint32_t kMaxMessage = 1024 * 1024;  // browsers cap host-bound messages at 4 GiB; we don't need that

bool readMessage(QByteArray& out) {
    std::uint32_t len = 0;
    if (std::fread(&len, sizeof len, 1, stdin) != 1) return false;
    if (len > kMaxMessage) return false;
    out.resize(qsizetype(len));
    return len == 0 || std::fread(out.data(), 1, len, stdin) == len;
}

void writeMessage(const QJsonObject& o) {
    QByteArray data = QJsonDocument(o).toJson(QJsonDocument::Compact);
    auto len = static_cast<std::uint32_t>(data.size());
    std::fwrite(&len, sizeof len, 1, stdout);
    std::fwrite(data.constData(), 1, data.size(), stdout);
    std::fflush(stdout);
}

QString daemonPath() {
    QString exe = QStringLiteral("fdl-daemon" FDL_EXE_SUFFIX);  // ".exe" on Windows (set by CMake)
    QString local = QDir(QCoreApplication::applicationDirPath()).filePath(exe);
    return QFile::exists(local) ? local : exe;  // fall back to PATH
}

// `start`: launch fdl-daemon if it isn't running (not for prefetches: merely opening a video
// page shouldn't start the app).
bool connectToDaemon(QLocalSocket& sock, bool start = true) {
    sock.connectToServer(fdl::ipcServerName());
    if (sock.waitForConnected(500)) return true;
    if (!start) return false;
    if (!QProcess::startDetached(daemonPath(), {})) return false;
    for (int i = 0; i < 40; ++i) {  // up to ~10 s for the GUI to come up
        QThread::msleep(250);
        sock.connectToServer(fdl::ipcServerName());
        if (sock.waitForConnected(250)) return true;
    }
    return false;
}

QJsonObject forward(const QJsonObject& msg, bool startDaemon = true) {
    QLocalSocket sock;
    if (!connectToDaemon(sock, startDaemon)) return {{"ok", false}, {"error", "cannot start or reach fdl-daemon"}};
    sock.write(QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n');
    if (!sock.waitForBytesWritten(2000)) return {{"ok", false}, {"error", "write to fdl-daemon failed"}};
    // Format lookups run yt-dlp, which can take a while on slow sites.
    const QString kind = msg.value(QStringLiteral("type")).toString();
    int timeout = kind == QStringLiteral("formats") ? 120000 : kind == QStringLiteral("show") ? 25000 : 5000;  // show waits for the window
    while (!sock.canReadLine())  // replies can span several reads
        if (!sock.waitForReadyRead(timeout)) return {{"ok", false}, {"error", "no reply from fdl-daemon"}};
    auto reply = QJsonDocument::fromJson(sock.readLine());
    return reply.isObject() ? reply.object() : QJsonObject{{"ok", true}};
}

}  // namespace

int main(int argc, char** argv) {
    fdl::platform::setBinaryStdio();
    QCoreApplication app(argc, argv);  // argv: Chrome passes the origin, Firefox the manifest path + id
    QByteArray raw;
    while (readMessage(raw)) {
        QJsonParseError err{};
        auto doc = QJsonDocument::fromJson(raw, &err);
        if (!doc.isObject()) {
            writeMessage({{"ok", false}, {"error", err.errorString()}});
            continue;
        }
        QJsonObject msg = doc.object();
        auto type = msg.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("ping")) {
            writeMessage({{"ok", true}, {"version", fdl::kVersion}});
        } else if (type == QStringLiteral("add") || type == QStringLiteral("show") || type == QStringLiteral("formats") ||
                   type == QStringLiteral("open")) {  // opening a finished file may need the engine started: it knows where it is
            writeMessage(forward(msg));
        } else if (type == QStringLiteral("prefetch") || type == QStringLiteral("smart") || type == QStringLiteral("status") ||
                   type == QStringLiteral("pause") || type == QStringLiteral("resume") || type == QStringLiteral("restart") || type == QStringLiteral("remove")) {  // never start the engine for these: nothing to show without it
            writeMessage(forward(msg, false));
        } else {
            writeMessage({{"ok", false}, {"error", "unknown message type"}});
        }
    }
    return 0;
}

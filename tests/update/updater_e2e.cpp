// The self-updater against a local stand-in for GitHub: release JSON, signed SHA256SUMS and a
// tarball whose install.sh leaves a mark. Checks the good path and every way it must refuse:
// a bad signature, a file that does not match the signed checksum, no release key, an older
// release, an installation that may not replace itself. Linux only (tar + bash).
#include <openssl/evp.h>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <map>
#include <nlohmann/json.hpp>

#include "fdl/service/update/Updater.hpp"
#include "fdl/update/Release.hpp"

using namespace fdl;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

struct Server {
    QTcpServer tcp;
    std::map<QString, QByteArray> files;
    Server() {
        QObject::connect(&tcp, &QTcpServer::newConnection, [this] {
            while (auto* s = tcp.nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::readyRead, [this, s] {
                    auto line = s->readLine();
                    if (!line.endsWith("\r\n") && !line.endsWith("\n")) return;
                    QString path = QString::fromLatin1(line.split(' ').value(1));
                    auto it = files.find(path);
                    QByteArray body = it == files.end() ? QByteArray() : it->second;
                    s->write((it == files.end() ? "HTTP/1.1 404 Not Found\r\n" : "HTTP/1.1 200 OK\r\n") + QByteArray("Content-Length: ") +
                             QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    s->disconnectFromHost();
                });
            }
        });
        tcp.listen(QHostAddress::LocalHost, 0);
    }
    QString url(const QString& path = {}) const { return QStringLiteral("http://127.0.0.1:%1%2").arg(tcp.serverPort()).arg(path); }
};

struct Keys {
    EVP_PKEY* key = nullptr;
    std::string pubHex;
    Keys() {
        EVP_PKEY_CTX* c = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
        EVP_PKEY_keygen_init(c);
        EVP_PKEY_keygen(c, &key);
        EVP_PKEY_CTX_free(c);
        unsigned char pub[32];
        std::size_t n = sizeof pub;
        EVP_PKEY_get_raw_public_key(key, pub, &n);
        for (unsigned char b : pub) pubHex += "0123456789abcdef"[b >> 4], pubHex += "0123456789abcdef"[b & 15];
    }
    ~Keys() { EVP_PKEY_free(key); }
    QByteArray sign(const QByteArray& m) const {
        unsigned char sig[64];
        std::size_t n = sizeof sig;
        EVP_MD_CTX* c = EVP_MD_CTX_new();
        EVP_DigestSignInit(c, nullptr, nullptr, nullptr, key);
        EVP_DigestSign(c, sig, &n, reinterpret_cast<const unsigned char*>(m.constData()), static_cast<std::size_t>(m.size()));
        EVP_MD_CTX_free(c);
        return QByteArray(reinterpret_cast<char*>(sig), static_cast<int>(n));
    }
};

QByteArray readAll(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Runs the updater to a final phase (or until `stopAt`).
QString settle(Updater& u, Updater::Phase stopAt = Updater::Phase::Failed) {
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    auto done = [&] {
        auto p = u.phase();
        return p == Updater::Phase::UpToDate || p == Updater::Phase::Available || p == Updater::Phase::Installed || p == Updater::Phase::Failed || p == stopAt;
    };
    QObject::connect(&u, &Updater::changed, &loop, [&] { if (done()) loop.quit(); });
    timeout.start(20000);
    if (!done()) loop.exec();
    return QString::fromStdString(u.status().value("phase", std::string{}));
}
}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    Keys keys;
    Server server;

    // A release 2.0.0 whose tarball's install.sh records its arguments.
    const QString pkg = tmp.filePath(QStringLiteral("pkg/fdl-2.0.0-linux-x86_64"));
    QDir().mkpath(pkg);
    QFile sh(pkg + QStringLiteral("/install.sh"));
    sh.open(QIODevice::WriteOnly);
    sh.write("#!/bin/bash\necho \"$@\" > \"$(dirname \"$0\")/../../installed-args.txt\"\nexit ${FAKE_INSTALL_EXIT:-0}\n");
    sh.close();
    const QString tarball = tmp.filePath(QStringLiteral("fdl-2.0.0-linux-x86_64.tar.gz"));
    QProcess tar;
    tar.start(QStringLiteral("tar"), {QStringLiteral("-czf"), tarball, QStringLiteral("-C"), tmp.filePath(QStringLiteral("pkg")), QStringLiteral("fdl-2.0.0-linux-x86_64")});
    tar.waitForFinished();
    const QByteArray tarBytes = readAll(tarball);
    const std::string sha = update::sha256Hex(tarball.toStdString());
    const QByteArray sums = QByteArray::fromStdString(sha) + "  fdl-2.0.0-linux-x86_64.tar.gz\n";

    auto release = [&](const QString& tag, bool withSums = true) {
        nlohmann::json assets = nlohmann::json::array();
        auto add = [&](const std::string& name) { assets.push_back({{"name", name}, {"browser_download_url", server.url(QStringLiteral("/dl/") + QString::fromStdString(name)).toStdString()}, {"size", 1}}); };
        add("fdl-2.0.0-linux-x86_64.tar.gz");
        if (withSums) add("SHA256SUMS"), add("SHA256SUMS.sig");
        return QByteArray::fromStdString(nlohmann::json{{"tag_name", tag.toStdString()}, {"html_url", "https://example.org/r"}, {"body", "What's new"}, {"assets", assets}}.dump());
    };
    server.files[QStringLiteral("/dl/fdl-2.0.0-linux-x86_64.tar.gz")] = tarBytes;
    server.files[QStringLiteral("/dl/SHA256SUMS")] = sums;
    server.files[QStringLiteral("/dl/SHA256SUMS.sig")] = keys.sign(sums);

    auto make = [&](const QString& current, const QString& pubkey, bool replaceable = true) {
        Updater::Config c;
        c.apiUrl = server.url(QStringLiteral("/api/latest"));
        c.currentVersion = current;
        c.publicKeyHex = pubkey;
        c.platform = QStringLiteral("linux-x86_64");
        c.workDir = tmp.filePath(QStringLiteral("work"));
        c.installPrefix = replaceable ? tmp.filePath(QStringLiteral("prefix")) : QString();
        return std::make_unique<Updater>(c);
    };
    const QString pub = QString::fromStdString(keys.pubHex);
    const QString marker = tmp.filePath(QStringLiteral("work/installed-args.txt"));
    const QString flag = tmp.filePath(QStringLiteral("work/stage"));
    (void)flag;

    // 1) up to date, and older/newer
    server.files[QStringLiteral("/api/latest")] = release(QStringLiteral("v2.0.0"));
    { auto u = make(QStringLiteral("2.0.0"), pub); u->check(); check(settle(*u) == "uptodate", "same version: up to date"); }
    { auto u = make(QStringLiteral("3.0.0"), pub); u->check(); check(settle(*u) == "uptodate", "older release than ours: up to date"); }
    server.files[QStringLiteral("/api/latest")] = release(QStringLiteral("garbage"));
    { auto u = make(QStringLiteral("1.0.0"), pub); u->check(); check(settle(*u) == "failed", "a tag that is no version: failed, not a crash"); }
    server.files[QStringLiteral("/api/latest")] = QByteArray("not json");
    { auto u = make(QStringLiteral("1.0.0"), pub); u->check(); check(settle(*u) == "failed", "garbage answer: failed"); }
    server.files.erase(QStringLiteral("/api/latest"));
    { auto u = make(QStringLiteral("1.0.0"), pub); u->check(); check(settle(*u) == "failed", "404 (no release yet): failed with a message"); }

    // 2) cases where the update is announced but never installed by fdl
    server.files[QStringLiteral("/api/latest")] = release(QStringLiteral("v2.0.0"));
    { auto u = make(QStringLiteral("1.0.0"), QString()); u->check(); check(settle(*u) == "available" && u->status()["manual"] == true, "no release key: available, manual"); }
    { auto u = make(QStringLiteral("1.0.0"), pub, false); u->check(); check(settle(*u) == "available" && u->status()["manual"] == true, "not replaceable (Flatpak, package): manual"); }
    server.files[QStringLiteral("/api/latest")] = release(QStringLiteral("v2.0.0"), false);
    { auto u = make(QStringLiteral("1.0.0"), pub); u->check(); check(settle(*u) == "available" && u->status()["manual"] == true, "release without signed sums: manual"); }
    server.files[QStringLiteral("/api/latest")] = release(QStringLiteral("v2.0.0"));

    // 3) the refusals
    {   // signature made by somebody else
        Keys other;
        auto u = make(QStringLiteral("1.0.0"), QString::fromStdString(other.pubHex));
        u->check(); settle(*u); u->install();
        check(settle(*u) == "failed" && u->status().value("error", std::string{}).find("signed") != std::string::npos, "wrong signing key: refused");
        check(!QFile::exists(marker), "  ... and nothing ran");
    }
    {   // the tarball is not what the signed sums say
        auto good = server.files[QStringLiteral("/dl/fdl-2.0.0-linux-x86_64.tar.gz")];
        server.files[QStringLiteral("/dl/fdl-2.0.0-linux-x86_64.tar.gz")] = good + "x";
        auto u = make(QStringLiteral("1.0.0"), pub);
        u->check(); settle(*u); u->install();
        check(settle(*u) == "failed" && u->status().value("error", std::string{}).find("checksum") != std::string::npos, "tampered download: refused");
        check(!QFile::exists(marker), "  ... and nothing ran");
        server.files[QStringLiteral("/dl/fdl-2.0.0-linux-x86_64.tar.gz")] = good;
    }
    {   // sums edited after signing
        auto good = server.files[QStringLiteral("/dl/SHA256SUMS")];
        server.files[QStringLiteral("/dl/SHA256SUMS")] = QByteArray(64, '0') + "  fdl-2.0.0-linux-x86_64.tar.gz\n";
        auto u = make(QStringLiteral("1.0.0"), pub);
        u->check(); settle(*u); u->install();
        check(settle(*u) == "failed", "edited checksum list: refused");
        server.files[QStringLiteral("/dl/SHA256SUMS")] = good;
    }

    // 4) the good path
    {
        auto u = make(QStringLiteral("1.0.0"), pub);
        u->check();
        { auto ph = settle(*u); std::printf("   status: %s\n", u->status().dump().c_str()); (void)ph; }
        check(u->phase() == Updater::Phase::Available && u->status()["manual"] == false && u->status()["version"] == "2.0.0", "1.0.0 -> 2.0.0 available, installable");
        u->install();
        check(settle(*u) == "installed", "signed, matching update installed");
        auto args = readAll(marker).trimmed();
        check(args.contains("--update") && args.contains(tmp.filePath(QStringLiteral("prefix")).toUtf8()), "install.sh got --update and the prefix");
    }
    std::printf(failures ? "FAILED: %d\n" : "OK\n", failures);
    return failures ? 1 : 0;
}

#pragma once
// Self-update from GitHub releases (see core/.../update/Release.hpp for what makes a release
// trusted). One state machine:
//
//   Idle -> Checking -> UpToDate | Available -> Downloading -> Installing -> Installed
//                                  \-> (Failed at any step; `error` says why)
//
// Where fdl cannot replace itself (Flatpak, a distribution package, a build directory, no
// signing key built in), an available update stays "Available" with `manual` set: the person
// is sent to the release page instead.
#include <QObject>
#include <QString>

#include <memory>
#include <nlohmann/json.hpp>

#include "fdl/update/Release.hpp"

class QNetworkAccessManager;
class QNetworkReply;
class QFile;

namespace fdl {

class Updater : public QObject {
    Q_OBJECT
public:
    enum class Phase { Idle, Checking, UpToDate, Available, Downloading, Installing, Installed, Failed };

    struct Config {
        QString apiUrl;              // GET -> a GitHub release object ("…/repos/<owner>/<repo>/releases/latest")
        QString currentVersion;
        QString publicKeyHex;        // Ed25519 release key; empty = installs are never automatic
        QString platform;            // update::platformTag()
        QString workDir;             // where downloads go
        QString installPrefix;       // Linux: where the running binaries live (…/bin/..); empty = not replaceable
    };

    explicit Updater(Config config, QObject* parent = nullptr);
    ~Updater() override;

    void check();    // asks GitHub (ignored while busy)
    void install();  // downloads, verifies and applies the available update

    Phase phase() const { return phase_; }
    nlohmann::json status() const;

    // True when this installation may replace itself (not Flatpak, not a system package, ...).
    static QString installPrefixForRunningBinary();

signals:
    void changed();

private:
    void set(Phase p, const QString& error = {});
    void fail(const QString& why) { set(Phase::Failed, why); }
    void onRelease(const QByteArray& body);
    QNetworkReply* get(const QString& url, bool api = false);
    void fetchSums();
    void download(const update::Asset& installer, const std::string& sha256);
    void apply(const QString& file);
    void applyWindows(const QString& file);
    void applyLinux(const QString& file);

    Config cfg_;
    std::unique_ptr<QNetworkAccessManager> net_;
    Phase phase_ = Phase::Idle;
    QString error_;
    std::optional<update::Release> release_;
    bool manual_ = false;
    qint64 got_ = 0, total_ = 0;
    QNetworkReply* reply_ = nullptr;
    std::unique_ptr<QFile> out_;
};

}  // namespace fdl

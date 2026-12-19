#include "fdl/service/update/Updater.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTimer>
#include <QUrl>

#include "fdl/Version.hpp"

namespace fdl {

namespace {
constexpr qint64 kMaxSmall = 1 << 20;            // release JSON, SHA256SUMS, signature
constexpr qint64 kMaxInstaller = qint64(1) << 30;

QString text(const std::string& s) { return QString::fromStdString(s); }

bool loopback(const QUrl& u) { return u.host() == QLatin1String("127.0.0.1") || u.host() == QLatin1String("localhost"); }
}  // namespace

Updater::Updater(Config config, QObject* parent)
    : QObject(parent), cfg_(std::move(config)), net_(std::make_unique<QNetworkAccessManager>()) {
    net_->setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

Updater::~Updater() {
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
    }
}

QString Updater::installPrefixForRunningBinary() {
    if (qEnvironmentVariableIsSet("FDL_NO_SELF_UPDATE") || qEnvironmentVariableIsSet("FLATPAK_ID") || QFile::exists(QStringLiteral("/.flatpak-info")))
        return {};
    const QDir bin(QCoreApplication::applicationDirPath());
#ifdef _WIN32
    return QFile::exists(bin.filePath(QStringLiteral("unins000.exe"))) ? bin.absolutePath() : QString{};  // the installer's uninstaller sits next to the programs
#else
    if (bin.dirName() != QLatin1String("bin")) return {};
    QDir prefix = bin;
    prefix.cdUp();
    // Only what fdl's own release installer put there (a developer's `install.sh` or a distribution package has no marker).
    if (!QFile::exists(prefix.filePath(QStringLiteral("share/fdl/release-install")))) return {};
    if (!QFileInfo(bin.absolutePath()).isWritable()) return {};
    return prefix.absolutePath();
#endif
}

nlohmann::json Updater::status() const {
    static const char* names[] = {"idle", "checking", "uptodate", "available", "downloading", "installing", "installed", "failed"};
    nlohmann::json j{{"phase", names[static_cast<int>(phase_)]}, {"current", cfg_.currentVersion.toStdString()}};
    if (release_) {
        j["version"] = update::toString(release_->version);
        j["notes"] = release_->notes.substr(0, 4000);
        j["page"] = release_->pageUrl;
        j["manual"] = manual_;
    }
    if (phase_ == Phase::Downloading) j["done"] = got_, j["total"] = total_;
    if (!error_.isEmpty()) j["error"] = error_.toStdString();
    return j;
}

void Updater::set(Phase p, const QString& error) {
    phase_ = p;
    error_ = error;
    emit changed();
}

QNetworkReply* Updater::get(const QString& url, bool api) {
    QUrl u(url);
    if (u.scheme() != QLatin1String("https") && !(u.scheme() == QLatin1String("http") && loopback(u))) return nullptr;
    QNetworkRequest req(u);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("fdl/") + cfg_.currentVersion);
    if (api) req.setRawHeader("Accept", "application/vnd.github+json");
    req.setTransferTimeout(30000);
    return net_->get(req);
}

void Updater::check() {
    if (phase_ == Phase::Checking || phase_ == Phase::Downloading || phase_ == Phase::Installing) return;
    reply_ = get(cfg_.apiUrl, true);
    if (!reply_) return fail(tr("The update address is not valid"));
    set(Phase::Checking);
    auto* r = reply_;
    connect(r, &QNetworkReply::finished, this, [this, r] {
        r->deleteLater();
        if (r != reply_) return;
        reply_ = nullptr;
        if (r->error() != QNetworkReply::NoError)
            return fail(r->error() == QNetworkReply::ContentNotFoundError ? tr("No release has been published yet")
                                                                          : tr("Could not reach GitHub: %1").arg(r->errorString()));
        onRelease(r->read(kMaxSmall));
    });
}

void Updater::onRelease(const QByteArray& body) {
    auto json = nlohmann::json::parse(body.constData(), body.constData() + body.size(), nullptr, false);
    auto release = update::parseRelease(json);
    auto current = update::parseVersion(cfg_.currentVersion.toStdString());
    if (!release || !current) return fail(tr("GitHub's answer was not understood"));
    release_ = std::move(release);
    if (!update::isNewer(release_->version, *current)) return set(Phase::UpToDate);
    // Can this installation replace itself with a release it can trust?
    manual_ = cfg_.publicKeyHex.isEmpty() || cfg_.installPrefix.isEmpty() || !update::installerFor(*release_, cfg_.platform.toStdString()) ||
              !release_->find("SHA256SUMS") || !release_->find("SHA256SUMS.sig");
    set(Phase::Available);
}

void Updater::install() {
    if (phase_ != Phase::Available || !release_ || manual_) return;
    const auto* installer = update::installerFor(*release_, cfg_.platform.toStdString());
    const auto* sums = release_->find("SHA256SUMS");
    const auto* sig = release_->find("SHA256SUMS.sig");
    if (!installer || !sums || !sig) return fail(tr("This release has no installer for this computer"));
    set(Phase::Downloading);
    got_ = total_ = 0;

    // 1) The signed list of checksums, 2) the installer it names.
    auto sumsReply = get(text(sums->url));
    auto sigReply = get(text(sig->url));
    if (!sumsReply || !sigReply) {
        delete sumsReply;
        delete sigReply;
        return fail(tr("The release's files are not on a secure address"));
    }
    auto pending = std::make_shared<int>(2);
    auto done = [this, sumsReply, sigReply, pending, installer = *installer] {
        if (--*pending > 0) return;
        const bool failed = sumsReply->error() != QNetworkReply::NoError || sigReply->error() != QNetworkReply::NoError;
        const QByteArray sumsText = sumsReply->read(kMaxSmall), sigBytes = sigReply->read(kMaxSmall);
        sumsReply->deleteLater();
        sigReply->deleteLater();
        if (phase_ != Phase::Downloading) return;
        if (failed) return fail(tr("Could not download the release's checksums"));
        if (!update::verifySignature(std::string(sumsText.constData(), static_cast<std::size_t>(sumsText.size())),
                                     std::string(sigBytes.constData(), static_cast<std::size_t>(sigBytes.size())), cfg_.publicKeyHex.toStdString()))
            return fail(tr("The release is not signed by fdl's release key: not installing it"));
        auto sha = update::checksumFor(std::string(sumsText.constData(), static_cast<std::size_t>(sumsText.size())), installer.name);
        if (!sha) return fail(tr("The signed checksums do not list %1").arg(text(installer.name)));
        download(installer, *sha);
    };
    connect(sumsReply, &QNetworkReply::finished, this, done);
    connect(sigReply, &QNetworkReply::finished, this, done);
}

void Updater::download(const update::Asset& installer, const std::string& sha256) {
    QDir().mkpath(cfg_.workDir);
    const QString path = QDir(cfg_.workDir).filePath(text(installer.name));
    out_ = std::make_unique<QFile>(path + QStringLiteral(".part"));
    if (!out_->open(QIODevice::WriteOnly | QIODevice::Truncate)) return fail(tr("Cannot write %1").arg(out_->fileName()));
    reply_ = get(text(installer.url));
    if (!reply_) return fail(tr("The installer is not on a secure address"));
    auto* r = reply_;
    connect(r, &QNetworkReply::downloadProgress, this, [this](qint64 done, qint64 total) {
        got_ = done;
        total_ = total;
        emit changed();
    });
    connect(r, &QNetworkReply::readyRead, this, [this, r] {
        if (!out_) return;
        if (got_ > kMaxInstaller || out_->write(r->readAll()) < 0) {
            out_->close();
            r->abort();
        }
    });
    connect(r, &QNetworkReply::finished, this, [this, r, path, sha256] {
        r->deleteLater();
        if (r != reply_) return;
        reply_ = nullptr;
        auto part = std::move(out_);
        const bool wrote = part && part->isOpen();
        if (part) part->close();
        if (r->error() != QNetworkReply::NoError || !wrote) {
            if (part) part->remove();
            return fail(tr("The download failed: %1").arg(r->errorString()));
        }
        if (update::sha256Hex(part->fileName().toStdString()) != sha256) {
            part->remove();
            return fail(tr("The downloaded file does not match its signed checksum: not installing it"));
        }
        QFile::remove(path);
        part->rename(path);
        apply(path);
    });
}

void Updater::apply(const QString& file) {
    set(Phase::Installing);
    if (cfg_.platform.startsWith(QLatin1String("windows"))) return applyWindows(file);
    applyLinux(file);
}

void Updater::applyWindows(const QString& file) {
    // The installer closes the running fdl programs itself (Restart Manager) and starts them again.
    if (!QProcess::startDetached(file, {QStringLiteral("/VERYSILENT"), QStringLiteral("/SUPPRESSMSGBOXES"), QStringLiteral("/NORESTART"),
                                        QStringLiteral("/CLOSEAPPLICATIONS"), QStringLiteral("/RESTARTAPPLICATIONS")}))
        return fail(tr("Could not start the installer"));
    set(Phase::Installed);
    QTimer::singleShot(1000, qApp, &QCoreApplication::quit);  // the files it replaces must not be in use
}

void Updater::applyLinux(const QString& file) {
    const QString stage = QDir(cfg_.workDir).filePath(QStringLiteral("stage"));
    QDir(stage).removeRecursively();
    QDir().mkpath(stage);
    QProcess tar;
    tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), file, QStringLiteral("-C"), stage});
    if (!tar.waitForFinished(120000) || tar.exitCode() != 0) {
        QDir(stage).removeRecursively();
        return fail(tr("Could not unpack the update (tar failed)"));
    }
    QString script;
    for (const auto& d : QDir(stage).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (QFile::exists(QDir(stage).filePath(d + QStringLiteral("/install.sh")))) script = QDir(stage).filePath(d + QStringLiteral("/install.sh"));
    if (script.isEmpty()) {
        QDir(stage).removeRecursively();
        return fail(tr("The update has no installer script"));
    }
    QProcess run;
    run.setProcessChannelMode(QProcess::MergedChannels);
    run.start(QStringLiteral("bash"), {script, QStringLiteral("--update"), QStringLiteral("--prefix"), cfg_.installPrefix});
    const bool ok = run.waitForFinished(180000) && run.exitCode() == 0;
    const QString tail = QString::fromUtf8(run.readAll()).trimmed().split(QLatin1Char('\n')).last();
    QDir(stage).removeRecursively();
    QFile::remove(file);
    if (!ok) return fail(tr("Installing the update failed: %1").arg(tail));
    set(Phase::Installed);
}

}  // namespace fdl

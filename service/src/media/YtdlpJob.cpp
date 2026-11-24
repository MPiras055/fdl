#include "fdl/service/media/YtdlpJob.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

#include <nlohmann/json.hpp>

#include "fdl/service/media/Cookies.hpp"
#include "fdl/service/platform/ProcessGroup.hpp"

namespace fdl {

namespace {

// Every yt-dlp runs in its own process group (see platform/ProcessGroup.hpp). The groups
// are also recorded on disk so a crashed fdl's leftovers can be cleaned up on the next start.
QString groupRegistry() {
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/ytdlp-groups");
}

void registerGroup(qint64 pgid, bool add) {
    QFile f(groupRegistry());
    QStringList groups;
    if (f.open(QIODevice::ReadOnly)) groups = QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts);
    f.close();
    groups.removeAll(QString::number(pgid));
    if (add) groups << QString::number(pgid);
    QDir().mkpath(QFileInfo(f).absolutePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(groups.join('\n').toUtf8());
}

using platform::signalGroup;
using platform::Stop;

}  // namespace

void YtdlpJob::cleanupOrphans() {
    QFile f(groupRegistry());
    if (!f.open(QIODevice::ReadOnly)) return;
    const auto groups = QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts);
    f.close();
    for (const auto& g : groups) {
        qint64 pgid = g.toLongLong();
        if (pgid > 1 && platform::groupRunsMediaTools(pgid)) signalGroup(pgid, Stop::Now);
    }
    f.remove();
}

QString YtdlpJob::executable() {
    QString exe = QStandardPaths::findExecutable(QStringLiteral("yt-dlp"));
    if (exe.isEmpty())  // GUI sessions often lack ~/.local/bin etc. in PATH
        exe = QStandardPaths::findExecutable(
            QStringLiteral("yt-dlp"),
            {QDir::homePath() + QStringLiteral("/.local/bin"), QStringLiteral("/usr/local/bin"),
             QStringLiteral("/opt/homebrew/bin")});
    return exe;
}

YtdlpJob::YtdlpJob(DownloadRequest req, QString dir, std::int64_t speedLimit, QStringList extraArgs, QObject* parent)
    : ExternalJob(parent), req_(std::move(req)), dir_(std::move(dir)), limit_(speedLimit), extraArgs_(std::move(extraArgs)) {
    info_.id = req_.id;
    info_.url = req_.url;
    info_.state = State::Paused;
}

YtdlpJob::~YtdlpJob() { killGroup(); }

void YtdlpJob::killGroup() {
    if (!running()) return;
    stopping_ = true;
    signalGroup(pgid_, Stop::Gently);  // ffmpeg finalizes and exits; yt-dlp dies
    if (!proc_->waitForFinished(1500)) {
        signalGroup(pgid_, Stop::Now);
        proc_->kill();
        proc_->waitForFinished(1000);
    }
    signalGroup(pgid_, Stop::Now);  // anything left in the group
    registerGroup(pgid_, false);
}

bool YtdlpJob::running() const { return proc_ && proc_->state() != QProcess::NotRunning; }

void YtdlpJob::start() {
    if (running()) return;
    QString exe = executable();
    if (exe.isEmpty()) return publish(State::Failed, "yt-dlp is not installed");

    QStringList args{
        QStringLiteral("--newline"), QStringLiteral("--progress"), QStringLiteral("--no-simulate"),
        QStringLiteral("--no-playlist"), QStringLiteral("--no-colors"),
        QStringLiteral("--progress-template"),
        QStringLiteral("download:FDLP %(progress.downloaded_bytes)s %(progress.total_bytes)s "
                       "%(progress.total_bytes_estimate)s %(progress.speed)s %(progress.eta)s"),
        QStringLiteral("--print"), QStringLiteral("before_dl:FDLN %(filename)s"),
        QStringLiteral("--print"), QStringLiteral("after_move:FDLF %(filepath)s"),
        QStringLiteral("-P"), dir_,
        QStringLiteral("-o"), QStringLiteral("%(title).150B [%(id)s].%(ext)s"),
        // yt-dlp's own HLS downloader reports progress and fetches fragments in parallel
        // (-N); it still hands over to ffmpeg by itself for streams it can't handle.
        QStringLiteral("--downloader"), QStringLiteral("m3u8:native"),
        // Fail instead of silently leaving out a fragment: a gap desyncs audio and video.
        QStringLiteral("--abort-on-unavailable-fragments"),
    };
    if (limit_ > 0) args << QStringLiteral("--limit-rate") << QString::number(limit_);
    if (!req_.referrer.empty()) args << QStringLiteral("--referer") << QString::fromStdString(req_.referrer);
    if (!req_.userAgent.empty()) args << QStringLiteral("--user-agent") << QString::fromStdString(req_.userAgent);
    if (!req_.proxy.empty()) args << QStringLiteral("--proxy") << QString::fromStdString(req_.proxy);
    args << extraArgs_;
    try {  // browser session cookies, if the extension sent them
        auto data = nlohmann::json::parse(req_.handlerData.empty() ? "{}" : req_.handlerData);
        if (auto it = data.find("cookies"); it != data.end()) {
            cookieFile_ = writeCookieFile(it->dump());
            if (cookieFile_) args << QStringLiteral("--cookies") << cookieFile_->fileName();
        }
    } catch (const std::exception&) {
        cookieFile_.reset();  // unreadable handler data: go without cookies
    }
    args << QStringLiteral("--") << QString::fromStdString(req_.url);

    QDir().mkpath(dir_);
    delete proc_;
    proc_ = new QProcess(this);
    proc_->setProcessChannelMode(QProcess::MergedChannels);
    platform::startInOwnGroup(*proc_);  // yt-dlp + its ffmpeg are stopped together
    connect(proc_, &QProcess::readyRead, this, &YtdlpJob::onOutput);
    connect(proc_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) { onFinished(code); });
    connect(proc_, &QProcess::started, this, [this] {
        pgid_ = proc_->processId();  // == its process group
        registerGroup(pgid_, true);
    });
    connect(proc_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            publish(State::Failed, ("cannot start yt-dlp (" + proc_->program() + ": " + proc_->errorString() +
                                    "); try reinstalling it").toStdString());
    });
    stopping_ = false;
    lastError_.clear();
    info_.note.clear();
    info_.speed = 0;
    info_.eta = -1;
    meter_.reset();
    lastProgressLine_ = QDateTime::currentDateTime();
    proc_->start(exe, args);
    publish(State::Probing);
    if (!sizePoll_) {
        // yt-dlp prints no progress when it delegates to ffmpeg (some HLS streams); then we
        // watch the partial files grow instead.
        sizePoll_ = new QTimer(this);
        connect(sizePoll_, &QTimer::timeout, this, &YtdlpJob::pollPartialFiles);
    }
    sizePoll_->start(1000);
}

void YtdlpJob::stop() {
    if (!running()) return;
    stopping_ = true;
    qint64 pid = pgid_;
    signalGroup(pid, Stop::Gently);  // yt-dlp and its ffmpeg; .part files stay for resuming
    QTimer::singleShot(3000, proc_, [p = proc_, pid] {
        if (p->state() != QProcess::NotRunning) p->kill();
        signalGroup(pid, Stop::Now);
    });
}

void YtdlpJob::pollPartialFiles() {
    if (!running()) return sizePoll_->stop();
    if (lastProgressLine_.msecsTo(QDateTime::currentDateTime()) < 2500 || info_.path.empty()) return;
    // "<name>.f1200.mp4.part", "<name>.mp4.part", "<name>.temp.mkv", fragment files...
    QFileInfo fi(QString::fromStdString(info_.path));
    QDir dir = fi.absoluteDir();
    std::int64_t total = 0;
    bool any = false;
    for (const auto& f : dir.entryInfoList({fi.completeBaseName() + QStringLiteral(".*")}, QDir::Files)) {
        auto n = f.fileName();
        if (n.endsWith(QStringLiteral(".part")) || n.contains(QStringLiteral(".part-Frag")) || n.contains(QStringLiteral(".temp."))) {
            total += f.size();
            any = true;
        }
    }
    if (!any) return;
    meter_.sample(total);
    info_.downloaded = total;
    info_.size = -1;  // unknown in this mode
    info_.speed = meter_.bytesPerSecond();
    info_.eta = -1;
    info_.activeConnections = 1;
    info_.segments = {Segment{0, -1, total}};
    info_.conns = {ConnInfo{true, info_.speed, 0}};
    publish(State::Downloading);
}

void YtdlpJob::remove(bool deleteFiles) {
    killGroup();
    if (!deleteFiles || info_.path.empty()) return;
    // yt-dlp's leftovers: "<name>.f137.mp4.part", "<name>.ytdl", fragments...
    QFileInfo fi(QString::fromStdString(info_.path));
    QDir dir = fi.absoluteDir();
    for (const auto& f : dir.entryList({fi.completeBaseName() + QStringLiteral(".*")}, QDir::Files))
        if (f.endsWith(QStringLiteral(".part")) || f.endsWith(QStringLiteral(".ytdl")) || f.contains(QStringLiteral(".part-Frag")))
            dir.remove(f);
}

void YtdlpJob::onOutput() {
    while (proc_->canReadLine()) {
        QString line = QString::fromUtf8(proc_->readLine()).trimmed();
        if (line.startsWith(QStringLiteral("FDLP "))) {
            lastProgressLine_ = QDateTime::currentDateTime();
            auto f = line.mid(5).split(' ');
            if (f.size() < 5) continue;
            bool ok = false;
            auto num = [&](int i) {
                double v = f[i].toDouble(&ok);
                return ok ? v : -1.0;
            };
            auto done = std::max<std::int64_t>(static_cast<std::int64_t>(num(0)), 0);
            double total = num(1) >= 0 ? num(1) : num(2);
            // yt-dlp's own speed restarts with every HTTP chunk; measure over a window instead.
            // The meter resets itself when the byte count drops (audio stream after video).
            meter_.sample(done);
            info_.downloaded = done;
            info_.size = total >= 0 ? static_cast<std::int64_t>(total) : -1;
            info_.speed = meter_.bytesPerSecond();
            info_.eta = info_.size > 0 && info_.speed > 1 ? double(info_.size - done) / info_.speed : -1;
            info_.activeConnections = 1;
            // One segment so the progress dialog's bar has something to draw.
            info_.segments = {Segment{0, info_.size > 0 ? info_.size - 1 : -1, done}};
            info_.conns = {ConnInfo{true, info_.speed, 0}};
            info_.maxConnections = info_.targetConnections = 1;
            publish(State::Downloading);
        } else if (line.startsWith(QStringLiteral("FDLN "))) {
            info_.path = line.mid(5).toStdString();
            info_.fileName = QFileInfo(line.mid(5)).fileName().toStdString();
            publish(State::Downloading);
        } else if (line.startsWith(QStringLiteral("FDLF "))) {
            info_.path = line.mid(5).toStdString();
            info_.fileName = QFileInfo(line.mid(5)).fileName().toStdString();
        } else if (line.contains(QStringLiteral("delegated to ffmpeg"))) {
            // yt-dlp's parallel HLS downloader can't take this stream; ffmpeg fetches one
            // fragment at a time over one connection.
            info_.note = line.contains(QStringLiteral("pycryptodomex"))
                             ? "slow: yt-dlp lacks AES support, run: pipx install --force \"yt-dlp[default]\""
                             : "slow: yt-dlp hands this stream to ffmpeg (one connection)";
            publish(info_.state);
        } else if (line.startsWith(QStringLiteral("ERROR:"))) {
            lastError_ = line.mid(6).trimmed();
        }
    }
}

void YtdlpJob::onFinished(int exitCode) {
    onOutput();
    cookieFile_.reset();  // yt-dlp has written its jar back by now; don't leave cookies around
    if (sizePoll_) sizePoll_->stop();
    signalGroup(pgid_, Stop::Now);  // no-op normally; catches a stray ffmpeg
    registerGroup(pgid_, false);
    info_.speed = 0;
    info_.eta = -1;
    for (auto& c : info_.conns) c = ConnInfo{};
    if (stopping_) return publish(State::Paused);
    if (exitCode == 0) {
        QFileInfo fi(QString::fromStdString(info_.path));
        if (fi.exists()) info_.size = info_.downloaded = fi.size();
        return publish(State::Completed);
    }
    publish(State::Failed, lastError_.isEmpty() ? "yt-dlp exited with code " + std::to_string(exitCode)
                                                : lastError_.toStdString());
}

void YtdlpJob::publish(State s, std::string error) {
    info_.state = s;
    info_.error = std::move(error);
    emit updated(info_);
}

}  // namespace fdl

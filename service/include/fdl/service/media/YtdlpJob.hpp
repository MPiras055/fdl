#pragma once
#include <QString>
#include <QDateTime>
#include <QStringList>
#include <QTemporaryFile>

#include <memory>

#include "fdl/service/media/ExternalJob.hpp"
#include "fdl/util/SpeedMeter.hpp"

class QProcess;
class QTimer;

namespace fdl {

// Runs yt-dlp for pages whose player streams through blob:/MSE URLs (YouTube etc.)
// and reports progress as DownloadInfo, like the engine does.
class YtdlpJob : public ExternalJob {
    Q_OBJECT
public:
    // Path to yt-dlp, or empty if it isn't installed.
    static QString executable();
    // Kills yt-dlp/ffmpeg process groups left behind by a crashed fdl (call at startup).
    static void cleanupOrphans();

    // `extraArgs`: format selection etc. (see fdl::ytdlpArgsFor).
    YtdlpJob(DownloadRequest req, QString dir, std::int64_t speedLimit, QStringList extraArgs = {},
             QObject* parent = nullptr);
    ~YtdlpJob() override;

    void start() override;
    void stop() override;  // pause: yt-dlp continues its .part files on the next start()
    bool running() const override;
    void remove(bool deleteFiles) override;
    const DownloadInfo& info() const { return info_; }

private:
    void onOutput();
    void pollPartialFiles();
    void killGroup();
    void onFinished(int exitCode);
    void publish(State s, std::string error = {});

    DownloadRequest req_;
    QString dir_;
    std::int64_t limit_;
    QStringList extraArgs_;
    std::unique_ptr<QTemporaryFile> cookieFile_;
    QTimer* sizePoll_ = nullptr;
    QDateTime lastProgressLine_;
    qint64 pgid_ = 0;  // yt-dlp's pid = its process group  // browser cookies for yt-dlp, 0600, auto-deleted
    QProcess* proc_ = nullptr;
    DownloadInfo info_;
    QString lastError_;
    SpeedMeter meter_;
    bool stopping_ = false;
};

}  // namespace fdl

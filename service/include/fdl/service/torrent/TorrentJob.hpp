#pragma once
// A BitTorrent download (a magnet link, a .torrent address or a local .torrent file), run by
// libtorrent inside the daemon. It reports DownloadInfo like every other job, so the queue,
// the list, the popup and the notifications treat it like any download.
//
//  * One shared libtorrent session (see TorrentJob.cpp) serves every torrent, so peers, DHT
//    and the listening port are shared.
//  * Pausing keeps everything: libtorrent's resume data (pieces, peers, the metadata of a
//    magnet) is written to <config>/torrents/<id>.resume and the files stay where they are.
//  * It stops when the download is complete: seeding is not on by default.
#include <QObject>
#include <QString>

#include <memory>

#include "fdl/engine/Engine.hpp"
#include "fdl/service/media/ExternalJob.hpp"
#include "fdl/util/RateEstimator.hpp"

class QNetworkAccessManager;
class QNetworkReply;

namespace fdl {

class TorrentJob : public ExternalJob {
    Q_OBJECT
public:
    static void setSpeedLimit(std::int64_t bytesPerSecond);  // all torrents together, 0 = unlimited

    // `dir`: where the torrent's files go.
    TorrentJob(DownloadRequest req, QString dir, QObject* parent = nullptr);
    ~TorrentJob() override;

    void start() override;
    void stop() override;
    bool running() const override { return active_; }
    void remove(bool deleteFiles) override;

    // Called by the session's event loop (TorrentJob.cpp); not for other callers.
    void poll();
    void onResumeData(const std::string& data);
    void onFailure(const std::string& text);

private:
    struct Impl;
    void begin();
    void launch();
    void fetchTorrentFile(const QString& url);
    void saveResume();
    void publish();

    DownloadRequest req_;
    QString dir_;
    std::unique_ptr<Impl> d_;
    DownloadInfo info_;
    RateEstimator rate_;
    bool active_ = false;
    bool finished_ = false;
    std::string error_;
};

}  // namespace fdl

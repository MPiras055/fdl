#include "fdl/service/torrent/TorrentJob.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/bencode.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/write_resume_data.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>

#include "fdl/model/Settings.hpp"

namespace fdl {
namespace {

namespace fs = std::filesystem;

// The session is only created when the first torrent is added (it opens a port and starts the
// DHT), so a speed limit set before that is remembered here.
std::int64_t g_limit = 0;
bool g_hubExists = false;

fs::path resumeDir() { return configDir() / "torrents"; }

// One session for every torrent: it owns the listening port, the DHT and the peer connections.
// A timer reads its alerts and lets each job look at its torrent; it runs only while there
// are torrents in it.
class Hub : public QObject {
public:
    static Hub& get() {
        static Hub* hub = new Hub;  // lives as long as the process (the session must outlive every job)
        g_hubExists = true;
        return *hub;
    }

    lt::session session;
    std::map<lt::sha1_hash, TorrentJob*> jobs;

    void attach(const lt::sha1_hash& h, TorrentJob* job) {
        jobs[h] = job;
        if (!timer_.isActive()) timer_.start(500);
    }
    void detach(const lt::sha1_hash& h) {
        jobs.erase(h);
        if (jobs.empty()) timer_.stop();
    }
    void limit(std::int64_t bytesPerSecond) {
        lt::settings_pack p;
        p.set_int(lt::settings_pack::download_rate_limit, static_cast<int>(std::min<std::int64_t>(bytesPerSecond, INT32_MAX)));
        session.apply_settings(p);
    }

private:
    static lt::settings_pack makePack() {
        lt::settings_pack p;
        p.set_str(lt::settings_pack::user_agent, "fdl/0.1");
        p.set_int(lt::settings_pack::alert_mask,
                  lt::alert_category::error | lt::alert_category::status | lt::alert_category::storage);
        return p;
    }
    Hub() : QObject(nullptr), session(makePack()) {
        connect(&timer_, &QTimer::timeout, this, [this] { tick(); });
        if (g_limit > 0) limit(g_limit);
    }

    void tick() {
        std::vector<lt::alert*> alerts;
        session.pop_alerts(&alerts);
        for (lt::alert* a : alerts) {
            if (auto* r = lt::alert_cast<lt::save_resume_data_alert>(a)) {
                if (auto it = jobs.find(r->handle.info_hashes().get_best()); it != jobs.end()) {
                    auto buf = lt::write_resume_data_buf(r->params);
                    it->second->onResumeData(std::string(buf.begin(), buf.end()));
                }
            } else if (auto* e = lt::alert_cast<lt::torrent_error_alert>(a)) {
                if (auto it = jobs.find(e->handle.info_hashes().get_best()); it != jobs.end())
                    it->second->onFailure(e->message());
            } else if (auto* f = lt::alert_cast<lt::file_error_alert>(a)) {
                if (auto it = jobs.find(f->handle.info_hashes().get_best()); it != jobs.end())
                    it->second->onFailure(f->message());
            }
        }
        auto copy = jobs;  // a job may detach itself while it looks
        for (auto& [h, job] : copy)
            if (jobs.count(h)) job->poll();
    }

    QTimer timer_;
};

std::string magnetName(const std::string& url) {
    lt::error_code ec;
    lt::add_torrent_params p = lt::parse_magnet_uri(url, ec);
    return ec ? std::string{} : p.name;
}

}  // namespace

struct TorrentJob::Impl {
    lt::torrent_handle handle;
    lt::sha1_hash hash;
    bool attached = false;
    QNetworkAccessManager* net = nullptr;
    QPointer<QNetworkReply> reply;
    std::shared_ptr<lt::torrent_info> ti;
    std::chrono::steady_clock::time_point savedAt = std::chrono::steady_clock::now();
};

void TorrentJob::setSpeedLimit(std::int64_t bytesPerSecond) {
    g_limit = bytesPerSecond;
    if (g_hubExists) Hub::get().limit(bytesPerSecond);
}

TorrentJob::TorrentJob(DownloadRequest req, QString dir, QObject* parent)
    : ExternalJob(parent), req_(std::move(req)), dir_(std::move(dir)), d_(std::make_unique<Impl>()) {
    info_.id = req_.id;
    info_.url = req_.url;
    info_.fileName = req_.fileName;
    info_.resumable = true;
}

TorrentJob::~TorrentJob() {
    if (d_->handle.is_valid()) {
        saveResume();
        // Give the session a moment to hand the resume data over; what is lost otherwise is
        // only the progress since the last periodic save.
        for (int i = 0; i < 10 && d_->attached; ++i) {
            if (!Hub::get().session.wait_for_alert(std::chrono::milliseconds(50))) continue;
            std::vector<lt::alert*> alerts;
            Hub::get().session.pop_alerts(&alerts);
            for (lt::alert* a : alerts)
                if (auto* r = lt::alert_cast<lt::save_resume_data_alert>(a)) {
                    if (r->handle == d_->handle) {
                        auto buf = lt::write_resume_data_buf(r->params);
                        onResumeData(std::string(buf.begin(), buf.end()));
                        i = 10;
                    }
                }
        }
        Hub::get().session.remove_torrent(d_->handle);
    }
    if (d_->attached) Hub::get().detach(d_->hash);
}

void TorrentJob::start() {
    if (info_.state == State::Completed) return;
    error_.clear();
    info_.error.clear();
    active_ = true;
    if (d_->handle.is_valid()) {
        d_->handle.resume();
        info_.state = State::Probing;
        return publish();
    }
    info_.state = State::Probing;
    publish();
    begin();
}

void TorrentJob::stop() {
    active_ = false;
    if (d_->reply) d_->reply->abort();
    if (d_->handle.is_valid()) {
        d_->handle.pause();
        saveResume();
    }
    info_.state = State::Paused;
    info_.speed = 0;
    info_.eta = -1;
    info_.activeConnections = 0;
    rate_.reset();
    publish();
}

void TorrentJob::remove(bool deleteFiles) {
    active_ = false;
    if (d_->reply) d_->reply->abort();
    if (!d_->handle.is_valid() && deleteFiles) {
        // Not loaded in this session (the daemon restarted since): load it paused, so
        // libtorrent knows which files are its own, then remove it with them.
        std::ifstream in(resumeDir() / (std::to_string(req_.id) + ".resume"), std::ios::binary);
        std::vector<char> buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!buf.empty()) {
            lt::error_code ec;
            lt::add_torrent_params p = lt::read_resume_data(buf, ec);
            if (!ec) {
                p.save_path = dir_.toStdString();
                p.flags |= lt::torrent_flags::paused;
                p.flags &= ~lt::torrent_flags::auto_managed;
                d_->handle = Hub::get().session.add_torrent(std::move(p), ec);
            }
        }
    }
    if (d_->handle.is_valid()) {
        Hub::get().session.remove_torrent(d_->handle, deleteFiles ? lt::session::delete_files : lt::remove_flags_t{});
        d_->handle = lt::torrent_handle{};
    }
    if (d_->attached) {
        Hub::get().detach(d_->hash);
        d_->attached = false;
    }
    std::error_code ec;
    fs::remove(resumeDir() / (std::to_string(req_.id) + ".resume"), ec);
}

// ---- adding --------------------------------------------------------------------------------

void TorrentJob::begin() {
    std::error_code fec;
    fs::create_directories(resumeDir(), fec);
    // A paused torrent that has been running before continues from its resume data (which also
    // carries the metadata of a magnet link, so it never has to be found again).
    std::ifstream in(resumeDir() / (std::to_string(req_.id) + ".resume"), std::ios::binary);
    std::vector<char> saved((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!saved.empty()) return launch();

    if (req_.url.rfind("magnet:", 0) == 0) return launch();
    QString url = QString::fromStdString(req_.url);
    if (url.startsWith(QStringLiteral("http://")) || url.startsWith(QStringLiteral("https://"))) return fetchTorrentFile(url);
    QString path = url.startsWith(QStringLiteral("file://")) ? QUrl(url).toLocalFile() : url;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return onFailure("Cannot read the torrent file " + path.toStdString());
    QByteArray bytes = f.readAll();
    try {
        d_->ti = std::make_shared<lt::torrent_info>(bytes.constData(), static_cast<int>(bytes.size()));
    } catch (const std::exception&) {
        return onFailure("That is not a valid torrent file");
    }
    launch();
}

void TorrentJob::fetchTorrentFile(const QString& url) {
    if (!d_->net) {
        d_->net = new QNetworkAccessManager(this);
        d_->net->setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
    }
    QNetworkRequest rq{QUrl(url)};
    if (!req_.userAgent.empty()) rq.setHeader(QNetworkRequest::UserAgentHeader, QString::fromStdString(req_.userAgent));
    if (!req_.referrer.empty()) rq.setRawHeader("Referer", QByteArray::fromStdString(req_.referrer));
    if (!req_.cookies.empty()) rq.setRawHeader("Cookie", QByteArray::fromStdString(req_.cookies));
    d_->reply = d_->net->get(rq);
    connect(d_->reply, &QNetworkReply::finished, this, [this] {
        QNetworkReply* r = d_->reply;
        if (!r) return;
        r->deleteLater();
        if (r->error() == QNetworkReply::OperationCanceledError) return;
        if (r->error() != QNetworkReply::NoError) return onFailure("Could not download the torrent file: " + r->errorString().toStdString());
        QByteArray bytes = r->read(8 << 20);
        try {
            d_->ti = std::make_shared<lt::torrent_info>(bytes.constData(), static_cast<int>(bytes.size()));
        } catch (const std::exception&) {
            return onFailure("That address is not a torrent file");
        }
        if (active_) launch();
    });
}

void TorrentJob::launch() {
    lt::error_code ec;
    lt::add_torrent_params p;
    std::ifstream in(resumeDir() / (std::to_string(req_.id) + ".resume"), std::ios::binary);
    std::vector<char> saved((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!saved.empty()) {
        p = lt::read_resume_data(saved, ec);
        if (ec) {
            p = lt::add_torrent_params{};
            ec.clear();
        }
    }
    if (p.info_hashes == lt::info_hash_t{} && !p.ti) {
        if (d_->ti) p.ti = d_->ti;
        else {
            p = lt::parse_magnet_uri(req_.url, ec);
            if (ec) return onFailure("This is not a valid magnet link");
        }
    }
    p.save_path = dir_.toStdString();
    p.flags &= ~lt::torrent_flags::auto_managed;
    p.flags &= ~lt::torrent_flags::paused;
    p.flags |= lt::torrent_flags::duplicate_is_error;
    // Peers named by the sender (a script, a test, a tracker-less private swarm): "host:port".
    try {
        auto data = req_.handlerData.empty() ? nlohmann::json::object() : nlohmann::json::parse(req_.handlerData);
        for (const auto& s : data.value("peers", nlohmann::json::array())) {
            std::string v = s.get<std::string>();
            auto colon = v.rfind(':');
            if (colon == std::string::npos) continue;
            lt::error_code pe;
            auto addr = lt::make_address(v.substr(0, colon), pe);
            if (!pe) p.peers.emplace_back(addr, static_cast<unsigned short>(std::stoi(v.substr(colon + 1))));
        }
    } catch (const std::exception&) {  // no peers named, or not well-formed: ignore
    }
    d_->hash = p.info_hashes.get_best();
    if (p.ti) d_->hash = p.ti->info_hashes().get_best();
    if (info_.fileName.empty()) info_.fileName = p.name.empty() ? magnetName(req_.url) : p.name;
    d_->handle = Hub::get().session.add_torrent(std::move(p), ec);
    if (ec == lt::error_code(lt::errors::duplicate_torrent)) return onFailure("This torrent is already in the list");
    if (ec) return onFailure("Could not start the torrent: " + ec.message());
    d_->hash = d_->handle.info_hashes().get_best();
    Hub::get().attach(d_->hash, this);
    d_->attached = true;
    publish();
}

// ---- running -------------------------------------------------------------------------------

void TorrentJob::saveResume() {
    if (!d_->handle.is_valid()) return;
    d_->handle.save_resume_data(lt::torrent_handle::save_info_dict);
    d_->savedAt = std::chrono::steady_clock::now();
}

void TorrentJob::onResumeData(const std::string& data) {
    std::error_code ec;
    fs::create_directories(resumeDir(), ec);
    const fs::path file = resumeDir() / (std::to_string(req_.id) + ".resume");
    std::ofstream(file.string() + ".tmp", std::ios::binary | std::ios::trunc).write(data.data(), static_cast<std::streamsize>(data.size()));
    fs::rename(file.string() + ".tmp", file, ec);
}

void TorrentJob::onFailure(const std::string& text) {
    if (!error_.empty()) return;
    error_ = text;
    active_ = false;
    if (d_->handle.is_valid()) d_->handle.pause();
    info_.state = State::Failed;
    info_.error = text;
    info_.speed = 0;
    publish();
}

void TorrentJob::poll() {
    if (!d_->handle.is_valid() || !error_.empty()) return;
    const lt::torrent_status st = d_->handle.status();
    if (!st.name.empty()) {
        info_.fileName = st.name;
        info_.path = (fs::path(dir_.toStdString()) / st.name).string();
    }
    info_.size = st.total_wanted > 0 ? st.total_wanted : -1;
    info_.downloaded = st.total_wanted_done;
    info_.activeConnections = st.num_peers;
    info_.targetConnections = info_.maxConnections = st.connections_limit;
    info_.wireBytes = st.total_download;
    info_.note = st.state == lt::torrent_status::downloading_metadata
                     ? "Finding peers and the file list (" + std::to_string(st.num_peers) + " peers)"
                     : std::to_string(st.num_seeds) + " seeds, " + std::to_string(st.num_peers) + " peers";

    const auto now = std::chrono::steady_clock::now();
    if (st.errc) return onFailure(st.errc.message());
    if (st.is_finished || st.state == lt::torrent_status::seeding || st.state == lt::torrent_status::finished) {
        if (!finished_) {
            finished_ = true;
            active_ = false;
            d_->handle.pause();  // not seeding unless asked: a download manager, not a seed box
            saveResume();
            info_.state = State::Completed;
            info_.downloaded = info_.size;
            info_.speed = 0;
            info_.eta = -1;
            info_.activeConnections = 0;
            publish();
        }
        return;
    }
    if (st.flags & lt::torrent_flags::paused) {
        info_.state = State::Paused;
    } else if (st.state == lt::torrent_status::downloading) {
        info_.state = State::Downloading;
        rate_.sample(info_.downloaded, now);
        info_.speed = rate_.bytesPerSecond();
        info_.eta = info_.size > 0 ? rate_.eta(info_.size - info_.downloaded, now) : -1;
    } else {
        info_.state = State::Probing;  // metadata, checking files
        info_.speed = 0;
    }
    if (now - d_->savedAt > std::chrono::seconds(30)) saveResume();
    publish();
}

void TorrentJob::publish() { emit updated(info_); }

}  // namespace fdl

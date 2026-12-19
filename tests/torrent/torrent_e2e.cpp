// BitTorrent end to end, on this machine only: a libtorrent session seeds a generated file on
// 127.0.0.1, and fdl's TorrentJob downloads it three ways: from a .torrent file, from a magnet
// link (metadata comes from the seeder), and again after a pause + a new job (resume data).
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/torrent_info.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include "fdl/model/Settings.hpp"
#include "fdl/service/torrent/TorrentJob.hpp"

namespace fs = std::filesystem;
using namespace fdl;

static int failures = 0;
#define CHECK(c, msg) do { if (!(c)) { std::printf("FAIL: %s\n", msg); ++failures; } else std::printf("ok:   %s\n", msg); } while (0)

static bool same(const fs::path& a, const fs::path& b) {
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(x), {}) == std::string(std::istreambuf_iterator<char>(y), {});
}

// Runs the Qt loop until `done()` or the time is up.
template <class F> static bool waitFor(F done, int ms) {
    QElapsedTimer t; t.start();
    while (!done() && t.elapsed() < ms) { QCoreApplication::processEvents(QEventLoop::AllEvents, 20); QThread::msleep(5); }
    return done();
}

static State run(TorrentJob& job, State& last, std::string& error, int ms) {
    QElapsedTimer clk; clk.start();
    QObject::connect(&job, &ExternalJob::updated, [&](const DownloadInfo& i) {
        last = i.state; error = i.error;
        if (std::getenv("TORRENT_TRACE")) std::printf("  t=%4lld ms state=%s %lld/%lld peers=%d %s\n", static_cast<long long>(clk.elapsed()), toString(i.state), (long long)i.downloaded, (long long)i.size, i.activeConnections, i.note.c_str());
    });
    job.start();
    waitFor([&] { return last == State::Completed || last == State::Failed; }, ms);
    return last;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    fs::path root = fs::temp_directory_path() / ("fdl-torrent-test-" + std::to_string(::getpid()));
    fs::create_directories(root / "seed");
    qputenv("XDG_CONFIG_HOME", QByteArray::fromStdString((root / "cfg").string()));

    // A 12 MiB file of noise.
    fs::path src = root / "seed" / "payload.bin";
    {
        std::mt19937_64 rng(7);
        std::ofstream o(src, std::ios::binary);
        for (int i = 0; i < (12 << 20) / 8; ++i) { auto v = rng(); o.write(reinterpret_cast<char*>(&v), 8); }
    }
    lt::file_storage fsr;
    lt::add_files(fsr, src.string());
    lt::create_torrent ct(fsr, 256 * 1024);
    lt::error_code ec;
    lt::set_piece_hashes(ct, (root / "seed").string(), ec);
    std::vector<char> meta;
    lt::bencode(std::back_inserter(meta), ct.generate());
    fs::path torrentFile = root / "payload.torrent";
    std::ofstream(torrentFile, std::ios::binary).write(meta.data(), static_cast<std::streamsize>(meta.size()));

    lt::settings_pack sp;
    sp.set_str(lt::settings_pack::listen_interfaces, "127.0.0.1:6899");
    sp.set_bool(lt::settings_pack::enable_dht, false);
    sp.set_bool(lt::settings_pack::enable_lsd, false);
    sp.set_bool(lt::settings_pack::enable_incoming_utp, false);  // a uTP attempt on loopback stalls 15 s before TCP is tried
    sp.set_bool(lt::settings_pack::allow_multiple_connections_per_ip, true);
    sp.set_int(lt::settings_pack::alert_mask, lt::alert_category::status);
    lt::session seeder(sp);
    lt::add_torrent_params sp2;
    sp2.ti = std::make_shared<lt::torrent_info>(meta.data(), static_cast<int>(meta.size()));
    sp2.save_path = (root / "seed").string();
    sp2.flags |= lt::torrent_flags::seed_mode;
    seeder.add_torrent(sp2);
    std::string hash;
    { std::stringstream ss; ss << sp2.ti->info_hashes().get_best(); hash = ss.str(); }
    // Let the seeder open its port before anyone connects: a first refused connection is retried
    // only after a long back-off, which made the first download here look slow.
    for (int i = 0; i < 40; ++i) {
        std::vector<lt::alert*> al;
        seeder.wait_for_alert(std::chrono::milliseconds(100));
        seeder.pop_alerts(&al);
        bool up = false;
        for (auto* a : al) up |= lt::alert_cast<lt::listen_succeeded_alert>(a) != nullptr;
        if (up) break;
    }
    const std::string peers = R"({"peers":["127.0.0.1:6899"]})";

    auto request = [&](DownloadId id, const std::string& url) {
        DownloadRequest r;
        r.id = id; r.url = url; r.handler = "torrent"; r.handlerData = peers;
        return r;
    };

    // 1. a .torrent file
    {
        fs::path dir = root / "d1";
        TorrentJob job(request(1, torrentFile.string()), QString::fromStdString(dir.string()));
        State st = State::Queued; std::string err;
        QElapsedTimer t; t.start();
        run(job, st, err, 60000);
        CHECK(st == State::Completed, "a .torrent file downloads");
        if (!err.empty()) std::printf("      error: %s\n", err.c_str());
        CHECK(fs::exists(dir / "payload.bin") && same(dir / "payload.bin", src), "the downloaded file is identical");
        std::printf("      %lld ms\n", static_cast<long long>(t.elapsed()));
        job.remove(true);
    }
    // 2. a magnet link: the file list comes from the seeder
    {
        fs::path dir = root / "d2";
        std::string magnet = "magnet:?xt=urn:btih:" + hash + "&dn=payload.bin";
        TorrentJob job(request(2, magnet), QString::fromStdString(dir.string()));
        State st = State::Queued; std::string err;
        run(job, st, err, 60000);
        CHECK(st == State::Completed, "a magnet link downloads (metadata fetched from a peer)");
        if (!err.empty()) std::printf("      error: %s\n", err.c_str());
        CHECK(fs::exists(dir / "payload.bin") && same(dir / "payload.bin", src), "the magnet's file is identical");
        job.remove(true);
    }
    // 3. pause, drop the job (as a daemon restart does), continue with a new one
    {
        fs::path dir = root / "d3";
        std::string magnet = "magnet:?xt=urn:btih:" + hash + "&dn=payload.bin";
        auto first = std::make_unique<TorrentJob>(request(3, magnet), QString::fromStdString(dir.string()));
        State st = State::Queued; std::string err;
        QObject::connect(first.get(), &ExternalJob::updated, [&](const DownloadInfo& i) { st = i.state; err = i.error; });
        first->start();
        waitFor([&] { return st == State::Downloading; }, 30000);
        first->stop();
        waitFor([&] { return st == State::Paused; }, 5000);
        CHECK(st == State::Paused, "pausing works");
        first.reset();
        CHECK(fs::exists(root / "cfg" / "fdl" / "torrents" / "3.resume") || fs::exists(root / "cfg" / "torrents" / "3.resume"), "resume data was kept");
        TorrentJob second(request(3, magnet), QString::fromStdString(dir.string()));
        st = State::Queued;
        run(second, st, err, 60000);
        CHECK(st == State::Completed, "a new job continues the paused torrent");
        CHECK(fs::exists(dir / "payload.bin") && same(dir / "payload.bin", src), "the continued file is identical");
        second.remove(true);
        waitFor([&] { return !fs::exists(dir / "payload.bin"); }, 5000);  // the session deletes in the background
        CHECK(!fs::exists(dir / "payload.bin"), "removing with files deletes the data");
    }
    // 4. nonsense is a clean failure, not a crash
    {
        TorrentJob job(request(4, "magnet:?xt=nonsense"), QString::fromStdString((root / "d4").string()));
        State st = State::Queued; std::string err;
        run(job, st, err, 5000);
        CHECK(st == State::Failed && !err.empty(), "a bad magnet link fails with a message");
    }
    fs::remove_all(root);
    std::printf("%s\n", failures ? "FAILED" : "all torrent checks passed");
    return failures ? 1 : 0;
}

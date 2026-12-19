// Headless front-end for the fdl engine: one download, progress on stderr.
#include "fdl/Version.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "fdl/engine/Engine.hpp"
#include "fdl/net/Url.hpp"

namespace {

std::atomic<bool> interrupted{false};
void onSignal(int) { interrupted = true; }

void usage() {
    std::cerr <<
        "usage: fdl-cli [options] URL...\n"
        "  Several URLs download at the same time (each finished path is printed when done).\n"
        "  -n N            connections (1-32, default 8)\n"
        "  -o FILE         output file\n"
        "  -d DIR          output directory (default: current directory)\n"
        "  -l RATE         speed limit, bytes/s (suffix k/m allowed)\n"
        "  -H 'K: V'       extra request header (repeatable)\n"
        "  --referer URL   --cookie STR   --user-agent STR   --proxy URL\n"
        "  --user U:P      basic/digest auth\n"
        "  -x              extract archives after downloading\n"
        "  --chunk SIZE    max bytes per HTTP request (k/m suffix), e.g. for YouTube streams\n"
        "  --resume-key K  resume data matches K instead of the URL (URL may change)\n"
        "  --fixed         use all -n connections at once (no adaptive ramp-up)\n"
        "  --hls           URL is an HLS playlist (default for URLs ending in .m3u8)\n"
        "  --checksum C    verify when done, e.g. sha256:<hex> (md5/sha1/sha256/sha512)\n"
        "  -q              quiet\n"
        "Ctrl-C pauses and saves resume data; run the same command again to resume.\n";
}

std::int64_t parseRate(const std::string& s) {
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end && (*end == 'k' || *end == 'K')) v *= 1024;
    if (end && (*end == 'm' || *end == 'M')) v *= 1024 * 1024;
    return static_cast<std::int64_t>(v);
}

std::string human(double bytes) {
    const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    int u = 0;
    while (bytes >= 1024 && u < 4) {
        bytes /= 1024;
        ++u;
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, u ? "%.1f %s" : "%.0f %s", bytes, units[u]);
    return buf;
}

// Several URLs at once: no progress line; each finished download's path goes to stdout as
// soon as it is done, failures to stderr. Exit code 0 only if all of them completed.
int downloadAll(fdl::Settings settings, const fdl::DownloadRequest& base, const std::vector<std::string>& urls, bool quiet) {
    settings.maxConcurrent = static_cast<int>(urls.size());
    std::mutex m;
    std::condition_variable cv;
    std::map<fdl::DownloadId, fdl::DownloadInfo> finished;
    fdl::Engine engine(settings);
    engine.onEvent([&](const fdl::DownloadInfo& i) {
        if (i.state != fdl::State::Completed && i.state != fdl::State::Failed && i.state != fdl::State::Paused) return;
        std::lock_guard lk(m);
        if (!finished.emplace(i.id, i).second) return;
        if (i.state == fdl::State::Completed) std::cout << i.path << '\n' << std::flush;  // seen right away
        else if (!quiet || i.state == fdl::State::Failed) std::cerr << i.url << ": " << (i.error.empty() ? toString(i.state) : i.error) << "\n";
        cv.notify_all();
    });
    std::vector<fdl::DownloadId> ids;
    for (const auto& url : urls) {
        fdl::DownloadRequest r = base;
        r.url = url;
        if (auto u = fdl::Url::parse(url); u && u->path.ends_with(".m3u8")) r.protocol = "hls";
        ids.push_back(engine.add(r));
    }
    bool pausing = false;
    std::unique_lock lk(m);
    while (finished.size() < ids.size()) {
        cv.wait_for(lk, std::chrono::milliseconds(200));
        if (interrupted && !pausing) {
            pausing = true;
            for (auto id : ids) engine.pause(id);
        }
    }
    lk.unlock();
    engine.shutdown();
    bool ok = std::all_of(finished.begin(), finished.end(), [](const auto& f) { return f.second.state == fdl::State::Completed; });
    return ok ? 0 : interrupted ? 130 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    fdl::Settings settings = fdl::Settings::defaults();
    settings.useCategories = false;
    settings.downloadDir = std::filesystem::current_path().string();
    settings.maxConcurrent = 1;
    settings.autoExtract = false;
    fdl::DownloadRequest req;
    std::vector<std::string> urls;
    bool quiet = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                usage();
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") { usage(); return 0; }
        if (a == "--version") { std::printf("fdl %s\n", fdl::kVersion); return 0; }
        else if (a == "-n") req.connections = std::atoi(next().c_str());
        else if (a == "-o") {
            std::filesystem::path p = next();
            req.fileName = p.filename().string();
            req.dir = std::filesystem::absolute(p).parent_path().string();
        }
        else if (a == "-d") req.dir = std::filesystem::absolute(next()).string();
        else if (a == "-l") settings.speedLimit = parseRate(next());
        else if (a == "-H") req.headers.push_back(next());
        else if (a == "--referer") req.referrer = next();
        else if (a == "--cookie") req.cookies = next();
        else if (a == "--user-agent") req.userAgent = next();
        else if (a == "--proxy") req.proxy = next();
        else if (a == "--user") {
            auto up = next();
            auto colon = up.find(':');
            req.username = up.substr(0, colon);
            if (colon != std::string::npos) req.password = up.substr(colon + 1);
        }
        else if (a == "-q") quiet = true;
        else if (a == "-x") settings.autoExtract = true;
        else if (a == "--fixed") settings.adaptiveConnections = false;
        else if (a == "--chunk") req.maxRequestSize = parseRate(next());
        else if (a == "--resume-key") req.resumeKey = next();
        else if (a == "--hls") req.protocol = "hls";
        else if (a == "--checksum") req.checksum = next();
        else if (!a.empty() && a[0] == '-') { usage(); return 2; }
        else urls.push_back(a);
    }
    if (urls.empty() || (urls.size() > 1 && !req.fileName.empty())) {
        usage();
        return 2;
    }
    if (urls.size() > 1) return downloadAll(settings, req, urls, quiet);
    req.url = urls[0];
    if (auto u = fdl::Url::parse(req.url); u && u->path.ends_with(".m3u8")) req.protocol = "hls";

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    std::mutex m;
    std::condition_variable cv;
    fdl::DownloadInfo last;
    bool done = false;

    fdl::Engine engine(settings);
    engine.onEvent([&](const fdl::DownloadInfo& i) {
        std::lock_guard lk(m);
        last = i;
        if (i.state == fdl::State::Completed || i.state == fdl::State::Failed || i.state == fdl::State::Paused)
            done = true;
        cv.notify_all();
    });
    auto id = engine.add(req);

    bool pausing = false;
    for (;;) {
        std::unique_lock lk(m);
        cv.wait_for(lk, std::chrono::milliseconds(500));
        if (interrupted && !pausing) {
            pausing = true;
            engine.pause(id);
        }
        if (!quiet && last.state == fdl::State::Downloading) {
            double pct = last.size > 0 ? 100.0 * static_cast<double>(last.downloaded) / static_cast<double>(last.size) : 0;
            std::fprintf(stderr, "\r%5.1f%%  %s / %s  %s/s  conns %d/%d  eta %s   ", pct,
                         human(static_cast<double>(last.downloaded)).c_str(),
                         last.size >= 0 ? human(static_cast<double>(last.size)).c_str() : "?",
                         human(last.speed).c_str(), last.activeConnections, last.targetConnections,
                         last.eta >= 0 ? (std::to_string(static_cast<long>(last.eta)) + "s").c_str() : "?");
        }
        if (!quiet && last.state == fdl::State::Extracting) {
            const auto& x = last.extract;
            double pct = x.total > 0 ? 100.0 * static_cast<double>(x.done) / static_cast<double>(x.total) : 0;
            if (!x.phase.empty())  // e.g. "Verifying checksum"
                std::fprintf(stderr, "\r%s %5.1f%%  %s/s   ", x.phase.c_str(), pct, human(x.speed).c_str());
            else
                std::fprintf(stderr, "\rextracting %5.1f%%  %d files  %s/s  threads %d   ", pct, x.filesDone,
                             human(x.speed).c_str(), x.threads);
        }
        if (done) break;
    }
    engine.shutdown();

    if (!quiet) std::fputc('\n', stderr);
    switch (last.state) {
    case fdl::State::Completed:
        if (!quiet) std::cerr << "saved " << last.path << " (" << human(static_cast<double>(last.downloaded)) << ")\n";
        if (!quiet && last.requests > 0) {
            std::fprintf(stderr, "network: %d requests (%d failed), %d connections opened, %.0f ms average wait, %s received for %s kept\n",
                         last.requests, last.failedRequests, last.newConnections, last.avgWaitMs,
                         human(static_cast<double>(last.wireBytes)).c_str(), human(static_cast<double>(last.downloaded)).c_str());
        }
        std::cout << last.path << "\n";
        if (last.extract.active) {
            if (!last.extract.error.empty()) {
                std::cerr << "extraction failed: " << last.extract.error << "\n";
                return 3;
            }
            if (!quiet)
                std::cerr << "extracted " << last.extract.filesDone << " files with " << last.extract.threads
                          << " thread(s) into " << last.extract.destDir << "\n";
            std::cout << last.extract.destDir << "\n";
        }
        return 0;
    case fdl::State::Paused:
        std::cerr << "paused at " << human(static_cast<double>(last.downloaded))
                  << (last.resumable ? "; run again to resume\n" : "; server does not support resume\n");
        return 130;
    default:
        std::cerr << "error: " << last.error << "\n";
        return 1;
    }
}

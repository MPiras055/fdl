// The engine (docs/ENGINE.md). EngineCore owns the threads and the parts, and is the glue
// between them: the network loop, the commands from other threads, and a download's lifecycle
//
//   Queued -> Probing -> Downloading -> (finishing) -> [post steps: Extracting] -> Completed
//               any error -> Failed;  pause / schedule -> Paused / Queued
//
// Parts: RequestPool (HTTP via libcurl), Limiter (speed limit), IoQueue (disk, one ordered lane
// per download), transfers (AnyTransfer: what to request and where the bytes go), post steps
// (AnyPostStep: checksum, extraction), WorkerPools (probe and post threads), MediaLookups
// (yt-dlp), Scheduler (which downloads run), Reporter (events, snapshots), ResumeStore.
#include "fdl/engine/Engine.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#include "fdl/engine/Limiter.hpp"
#include "fdl/engine/Placement.hpp"
#include "fdl/engine/Reporter.hpp"
#include "fdl/engine/RequestPool.hpp"
#include "fdl/engine/ResumeStore.hpp"
#include "fdl/engine/Scheduler.hpp"
#include "fdl/engine/Task.hpp"
#include "fdl/engine/TaskEvents.hpp"
#include "fdl/engine/WorkerPool.hpp"
#include "fdl/io/IoQueue.hpp"
#include "fdl/platform/Thread.hpp"

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace fdl {

namespace {
constexpr auto kTickInterval = std::chrono::milliseconds(25);
constexpr auto kEventInterval = std::chrono::milliseconds(250);
constexpr auto kFlushInterval = std::chrono::seconds(1);
constexpr auto kControlInterval = std::chrono::seconds(2);
constexpr int kProbeThreads = 4;
constexpr int kPostThreads = 2;
constexpr int kLookupThreads = 4;  // yt-dlp runs: seconds each, must not delay HLS playlist loads
}  // namespace

class EngineCore {
public:
    explicit EngineCore(Settings s) : settings(std::move(s)) {
        limiter.setRate(settings.speedLimit);
        network = std::thread([this] {
            platform::setThreadName("fdl-net");
            run();
        });
    }

    // Declaration order is construction order; destruction runs in reverse, after shutdown().
    Settings settings;
    Limiter limiter;
    RequestPool requests{limiter};
    std::unique_ptr<IoQueue> io = std::make_unique<IoQueue>([this] { requests.wakeup(); });  // drained: resume
    TaskEvents events{*this};
    WorkerPool probes{"fdl-probe", kProbeThreads};
    WorkerPool post{"fdl-post", kPostThreads};
    WorkerPool lookupPool{"fdl-lookup", kLookupThreads, 32};
    MediaLookups lookups{lookupPool};
    Reporter reporter;
    TransferContext ctx{requests, *io, settings, probes, events};
    PostContext postCtx{post, events, settings};
    std::map<DownloadId, std::unique_ptr<Task>> tasks;  // ordered by id = queue order

    std::atomic<bool> stop{false};
    std::atomic<DownloadId> nextId{1};
    std::mutex cmdMutex;
    std::vector<std::function<void()>> commands;
    std::thread network;  // last: starts once everything above exists

    // ---- threading -------------------------------------------------------------------------

    // From any thread: run `fn` on the network thread.
    void post_(std::function<void()> fn) {
        {
            std::lock_guard lk(cmdMutex);
            commands.push_back(std::move(fn));
        }
        requests.wakeup();
    }

    void run() {
        Clock::time_point lastTick{};
        std::vector<std::function<void()>> cmds;  // swapped with `commands`: both keep their capacity
        while (!stop) {
            {
                std::lock_guard lk(cmdMutex);
                cmds.swap(commands);
            }
            const bool hadCommands = !cmds.empty();
            for (auto& c : cmds) c();
            cmds.clear();

            limiter.refill(Clock::now());
            requests.resumeWaiting(limiter.hasTokens(), [&](const Request& r) { return io->hasRoom(r.task->req.id); });
            requests.perform();  // the network: onData callbacks happen in here
            requests.drainFinished([](Request* r, CURLcode rc) { r->task->visit([&](auto& t) { t.onDone(*r, rc); }); });

            // Housekeeping (speed meters, connection control, events) needs no more than ~40 Hz;
            // under load poll() returns for every packet, and doing it each time costs CPU
            // for nothing. Commands and finished requests refill slots themselves (fill()).
            auto now = Clock::now();
            bool tickSkipped = false;
            if (hadCommands || now - lastTick >= kTickInterval) {
                lastTick = now;
                for (auto& [id, t] : tasks) tick(*t, now);
                startQueued();
            } else {
                tickSkipped = true;
            }

            int wait = limiter.waitMs(requests.anyWaitingForTokens());
            if (tickSkipped) {  // wake when the skipped tick is due, not a whole poll timeout later
                auto due = std::chrono::duration_cast<std::chrono::milliseconds>(lastTick + kTickInterval - Clock::now()).count();
                wait = std::min<int>(wait, static_cast<int>(std::max<long long>(due, 1)));
            }
            requests.poll(wait);
        }
        for (auto& [id, t] : tasks) {
            bool wasActive = t->state == State::Downloading;
            cancelPost(*t);
            stopTransfer(*t);
            if (wasActive) flushSidecar(*t);
        }
    }

    void shutdown() {
        if (!network.joinable()) return;
        stop = true;
        requests.wakeup();
        network.join();
        probes.stop();  // running probes and lookups are cancelled; their results are dropped
        lookupPool.stop();
        post.stop();
        io.reset();     // writes everything still queued (data, then the final sidecars)
    }

    // ---- per-download housekeeping (every loop iteration) ----------------------------------

    void tick(Task& t, Clock::time_point now) {
        if (t.state == State::Extracting) {
            if (!t.post.empty()) std::visit([&](auto& s) { s.progress(t, now); }, t.post.front());
            if (now - t.lastEvent >= kEventInterval) emit(t);
            return;
        }
        if (t.state != State::Downloading) return;  // Probing: the result arrives as a message
        if (*t.ioFailed && !t.finishing) return failed(t, "disk write failed");
        t.meter.sample(t.visit([](const auto& tr) { return tr.downloaded(); }), now);
        t.speed = t.meter.bytesPerSecond();
        t.shown.sample(t.visit([](const auto& tr) { return tr.downloaded(); }), now);
        t.visit([&](auto& tr) { tr.sample(now); });
        // Many small requests settle within a second, so their window is judged twice as often.
        if (now - t.lastControl >= (std::holds_alternative<HlsTransfer>(*t.transfer) ? kControlInterval / 2 : kControlInterval)) t.updateControl(now);
        t.visit([](auto& tr) { tr.fill(); });
        if (t.state != State::Downloading) return;
        if (now - t.lastFlush >= kFlushInterval) flushSidecar(t);
        if (t.dirty || now - t.lastEvent >= kEventInterval) emit(t);
    }

    void startQueued() {
        auto d = schedule(tasks, settings);
        for (Task* t : d.sendBack) suspend(*t, State::Queued);
        for (Task* t : d.start) begin(*t);
    }

    // ---- lifecycle ---------------------------------------------------------------------------

    void begin(Task& t) {
        t.maxConns = std::clamp(t.req.connections > 0 ? t.req.connections : settings.connections, 1, 32);
        if (t.prepared) {  // resumed within this session: no probe
            std::string err;
            if (!t.file->isOpen() && !t.file->open(t.paths.part, &err)) return setState(t, State::Failed, err);
            t.freshFailureFlag(*io);  // writes that failed before stay skipped
            return startDownloading(t);
        }
        setState(t, State::Probing);
        t.visit([](auto& tr) { tr.begin(); });
    }

    void startDownloading(Task& t) {
        t.meter.reset();
        t.shown.reset();
        t.resetControl(settings.adaptiveConnections);
        t.visit([](auto& tr) { tr.resetMeters(); });
        flushSidecar(t);
        setState(t, State::Downloading);
        t.visit([](auto& tr) { tr.fill(); });
    }

    // Stops the transfer; results of work it started before are dropped when they arrive.
    void stopTransfer(Task& t) {
        ++t.generation;
        t.visit([](auto& tr) { tr.stop(); });
    }

    void cancelPost(Task& t) {
        for (auto& step : t.post) std::visit([](auto& s) { s.cancel(); }, step);
    }

    void suspend(Task& t, State to) {
        stopTransfer(t);
        if (t.prepared) flushSidecar(t);
        t.speed = 0;
        setState(t, to);
    }

    void failed(Task& t, std::string error) {
        stopTransfer(t);
        flushSidecar(t);
        t.speed = 0;
        setState(t, State::Failed, std::move(error));
    }

    // All data is received: the rest (final length, rename, cleanup) runs on the download's
    // disk lane after its last queued write, which then reports back to onFinished().
    void finish(Task& t) {
        if (t.finishing) return;
        t.finishing = true;
        stopTransfer(t);
        t.lane.post([this, id = t.req.id, file = t.file, failed = t.ioFailed,
                     size = t.visit([](const auto& tr) { return tr.finalSize(); }), paths = t.paths,
                     scratch = t.visit([](const auto& tr) { return tr.scratchDir(); })] {
            std::string err;
            std::error_code ec;
            fs::path final = paths.final;
            if (*failed) {
                err = "disk write failed";
            } else {
                if (size >= 0) file->resize(size);
                fs::create_directories(final.parent_path(), ec);  // the folder may have been removed meanwhile
                if (fs::exists(final, ec)) final = pickFreePath(final);  // something appeared there meanwhile
                if (!fs::exists(paths.part, ec)) {
                    // The partial file was deleted under us (a cleanup, the user, a sync tool). The data is
                    // still reachable through the open handle: keep it rather than lose a long download.
                    if (!file->saveCopy(final)) err = "the partial file " + paths.part.filename().string() + " disappeared and could not be recovered";
                    file->close();
                } else {
                    file->close();
                    fs::rename(paths.part, final, ec);
                    if (ec) {
                        // Across file systems (or onto a share) rename can't work: copy, then drop the original.
                        std::error_code cp;
                        fs::copy_file(paths.part, final, fs::copy_options::overwrite_existing, cp);
                        if (cp) err = "cannot move the finished file to " + final.parent_path().string() + ": " + ec.message();
                        else fs::remove(paths.part, cp);
                    }
                }
            }
            if (err.empty()) {
                fs::remove(paths.sidecar, ec);
                if (!scratch.empty()) fs::remove_all(scratch, ec);
            }
            post_([this, id, final, err] { onFinished(id, final, err); });
        });
    }

    void onFinished(DownloadId id, const fs::path& final, const std::string& err) {
        auto it = tasks.find(id);
        if (it == tasks.end()) return;  // removed meanwhile
        Task& t = *it->second;
        t.finishing = false;
        t.speed = 0;
        if (!err.empty()) return failed(t, err);
        t.paths.final = final;
        t.post = makePostSteps(t, settings);
        startNextStep(t);
    }

    void startNextStep(Task& t) {
        if (t.post.empty()) return setState(t, State::Completed);
        setState(t, State::Extracting);
        std::visit([&](auto& s) { s.start(t, postCtx); }, t.post.front());
    }

    void stepDone(Task& t) {
        if (t.state != State::Extracting || t.post.empty()) return;
        StepOutcome out = std::visit([&](auto& s) { return s.finish(t); }, t.post.front());
        t.post.pop_front();
        if (out.ok) return startNextStep(t);
        t.post.clear();
        if (out.redownload) {  // the file is wrong: resuming downloads it again
            t.prepared = false;
            t.visit([](auto& tr) { tr.forget(); });
        }
        setState(t, State::Failed, out.error);
    }

    // ---- resume data and events ------------------------------------------------------------

    void flushSidecar(Task& t) {
        t.lastFlush = Clock::now();
        if (!t.prepared || t.state == State::Completed || t.finishing) return;
        if (!t.visit([](const auto& tr) { return tr.resumable(); })) return;
        saveResumeData(t.lane, t.paths.sidecar, t.req, t.visit([](const auto& tr) { return tr.resumeRecord(); }));
        t.visit([](auto& tr) { tr.resumeRecordQueued(); });
    }

    void setState(Task& t, State s, std::string err = {}) {
        t.state = s;
        t.error = std::move(err);
        emit(t);
    }

    void emit(Task& t) {
        DownloadInfo i;
        i.id = t.req.id;
        i.url = t.req.url;
        i.path = t.paths.final.empty() ? std::string{} : t.paths.final.string();
        i.fileName = t.paths.final.empty() ? t.req.fileName : t.paths.final.filename().string();
        i.state = t.state;
        i.error = t.error;
        i.speed = t.state == State::Downloading ? t.shown.bytesPerSecond() : 0;
        t.visit([&](const auto& tr) {
            i.resumable = tr.resumable();
            i.activeConnections = tr.activeRequests();
            tr.describe(i);
        });
        if (i.size > 0 && t.state == State::Downloading) i.eta = t.shown.eta(i.size - i.downloaded, Clock::now());
        i.wireBytes = t.stats.wireBytes;
        i.requests = t.stats.requests;
        i.failedRequests = t.stats.failed;
        i.newConnections = t.stats.newConnections;
        i.avgWaitMs = t.stats.requests > 0 ? t.stats.waitSeconds * 1000.0 / t.stats.requests : 0;
        i.extract = t.extract;
        t.dirty = false;
        t.lastEvent = Clock::now();
        reporter.publish(i);
    }

    // ---- commands (network thread) ---------------------------------------------------------

    void cmdAdd(DownloadRequest req) {
        auto t = std::make_unique<Task>(std::move(req), *io);
        makeTransfer(*t, ctx);
        t->state = t->req.startPaused ? State::Paused : State::Queued;
        Task& ref = *t;
        tasks[ref.req.id] = std::move(t);
        emit(ref);
    }

    void cmdPause(DownloadId id) {
        auto it = tasks.find(id);
        if (it == tasks.end()) return;
        auto s = it->second->state;
        if (s == State::Queued || s == State::Probing || s == State::Downloading) suspend(*it->second, State::Paused);
    }

    void cmdResume(DownloadId id) {
        auto it = tasks.find(id);
        if (it == tasks.end()) return;
        Task& t = *it->second;
        if (t.state != State::Paused && t.state != State::Failed) return;
        if (t.state == State::Failed) {
            t.visit([](auto& tr) { tr.clearRetries(); });
            if (!t.visit([](const auto& tr) { return tr.resumable(); }) && t.prepared) {  // restart from scratch
                t.freshFile(*io);  // queued writes keep the old one
                t.lane.post([part = t.paths.part] {
                    std::error_code ec;
                    fs::remove(part, ec);
                });
                t.prepared = false;
                t.visit([](auto& tr) { tr.forget(); });
            }
        }
        setState(t, State::Queued);
    }

    void cmdRemove(DownloadId id, bool deleteFiles) {
        auto it = tasks.find(id);
        if (it == tasks.end()) return;
        Task& t = *it->second;
        stopTransfer(t);
        cancelPost(t);
        if (deleteFiles && !t.paths.final.empty()) {
            // After the queued writes, which would otherwise recreate what's deleted here.
            *t.ioFailed = true;
            t.lane.post([paths = t.paths, scratch = t.visit([](const auto& tr) { return tr.scratchDir(); }),
                         completed = t.state == State::Completed] {
                std::error_code ec;
                fs::remove(paths.part, ec);
                fs::remove(paths.sidecar, ec);
                if (!scratch.empty()) fs::remove_all(scratch, ec);
                if (completed) fs::remove(paths.final, ec);
            });
        } else if (t.prepared && t.state != State::Completed) {
            flushSidecar(t);
        }
        tasks.erase(it);
        reporter.erase(id);
    }
};

// ---- TaskEvents ------------------------------------------------------------------------------

void TaskEvents::prepared(Task& t) { core_.startDownloading(t); }
void TaskEvents::transferred(Task& t) { core_.finish(t); }
void TaskEvents::failed(Task& t, std::string error) { core_.failed(t, std::move(error)); }
void TaskEvents::completedEmpty(Task& t) { core_.setState(t, State::Completed); }
void TaskEvents::stepDone(Task& t) { core_.stepDone(t); }

void TaskEvents::deliver(DownloadId id, std::uint64_t generation, std::function<void(Task&)> fn) {
    core_.post_([&core = core_, id, generation, fn = std::move(fn)] {
        auto it = core.tasks.find(id);
        if (it != core.tasks.end() && it->second->generation == generation) fn(*it->second);
    });
}

// ---- public API (any thread) -----------------------------------------------------------------

Engine::Engine(Settings settings) : d(std::make_unique<EngineCore>(std::move(settings))) {}

Engine::~Engine() { shutdown(); }

void Engine::shutdown() { d->shutdown(); }

void Engine::onEvent(EventFn fn) { d->reporter.setCallback(std::move(fn)); }

DownloadId Engine::add(DownloadRequest req) {
    if (req.id == 0) {
        req.id = d->nextId++;
    } else {
        DownloadId cur = d->nextId;
        while (req.id >= cur && !d->nextId.compare_exchange_weak(cur, req.id + 1)) {
        }
    }
    DownloadId id = req.id;
    d->post_([this, req = std::move(req)]() mutable { d->cmdAdd(std::move(req)); });
    return id;
}

void Engine::pause(DownloadId id) {
    d->post_([this, id] { d->cmdPause(id); });
}

void Engine::resume(DownloadId id) {
    d->post_([this, id] { d->cmdResume(id); });
}

void Engine::remove(DownloadId id, bool deleteFiles) {
    d->post_([this, id, deleteFiles] { d->cmdRemove(id, deleteFiles); });
}

void Engine::setSettings(const Settings& s) {
    d->post_([this, s] {
        d->settings = s;
        d->limiter.setRate(s.speedLimit);
    });
}

void Engine::setSpeedLimit(std::int64_t bps) {
    d->post_([this, bps] {
        d->settings.speedLimit = bps;
        d->limiter.setRate(bps);
    });
}

std::vector<DownloadInfo> Engine::snapshot() const { return d->reporter.snapshot(); }

void Engine::lookupMedia(const std::string& url, const MediaContext& ctx, bool fresh, MediaLookups::Callback done) {
    d->lookups.lookup(url, ctx, fresh, std::move(done));
}

void Engine::prefetchMedia(const std::string& url, const MediaContext& ctx) { d->lookups.prefetch(url, ctx); }

}  // namespace fdl

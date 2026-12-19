#pragma once
// One download as the engine sees it: the request, its state, its files, its speed and
// connection count, and its post-processing. What is specific to *how* it downloads lives
// in its Transfer. Engine thread only (the file and failure flag are shared with queued
// disk work, which is why they are shared_ptrs).
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "fdl/engine/ConnectionController.hpp"
#include "fdl/engine/Placement.hpp"
#include "fdl/engine/PostProcess.hpp"
#include "fdl/engine/Transfers.hpp"
#include "fdl/io/LaneWriter.hpp"
#include "fdl/model/Download.hpp"
#include "fdl/util/RateEstimator.hpp"
#include "fdl/util/SpeedMeter.hpp"

namespace fdl {

// Counted over every request of a download, finished or not.
struct TransferStats {
    std::int64_t wireBytes = 0;  // body bytes received, including what was thrown away (split ranges, failed fragments)
    int requests = 0;
    int failed = 0;              // requests that ended in an error
    int newConnections = 0;      // TCP/TLS connections opened (the rest reused one)
    double waitSeconds = 0;      // summed time from request sent to first byte (the server's delay)
};

struct Task {
    using Clock = std::chrono::steady_clock;

    Task(DownloadRequest request, IoQueue& io);

    DownloadRequest req;
    State state = State::Queued;
    std::string error;
    bool prepared = false;   // files open, layout known: a resume in this session skips the probe
    bool finishing = false;  // the final rename is queued on the disk lane
    bool dirty = true;       // something changed: send an event soon
    // Increased whenever the engine stops the download (pause, failure, removal): results of
    // work started before (a probe, a checksum) are dropped when they arrive.
    std::uint64_t generation = 0;

    // ---- files ----
    DownloadPaths paths;
    // Queued disk work holds on to the file and the failure flag, so the engine never closes
    // or reuses them while writes may be pending: freshFile() replaces them instead.
    std::shared_ptr<File> file;
    std::shared_ptr<std::atomic<bool>> ioFailed;
    LaneWriter lane;  // this download's disk lane, bound to `file` and `ioFailed`
    void freshFile(IoQueue& io);         // new File and failure flag (a re-prepared download)
    void freshFailureFlag(IoQueue& io);  // same file, but writes that failed before are left behind

    std::optional<AnyTransfer> transfer;  // set right after construction (makeTransfer)
    // Calls f(the transfer as its concrete type).
    template <class F>
    decltype(auto) visit(F&& f) {
        if (!transfer) throw std::logic_error("task without a transfer");  // makeTransfer() always sets it
        return std::visit(std::forward<F>(f), *transfer);
    }
    template <class F>
    decltype(auto) visit(F&& f) const {
        if (!transfer) throw std::logic_error("task without a transfer");
        return std::visit(std::forward<F>(f), *transfer);
    }

    // ---- speed and connection count ----
    int maxConns = 8;
    SpeedMeter meter;
    double speed = 0;           // raw (a few seconds' window): what the connection controller and the connection views use
    RateEstimator shown;        // calm: what the speed and time left on screen come from
    ConnectionController ctl;
    Clock::time_point ctlStart{}, lastControl{};
    std::int64_t ctlBytes = 0;
    // What the network did for this download, to tell where the time goes (see TransferStats).
    TransferStats stats;
    int ctlErrors = 0;  // push-back answers (429/503, refused connections) since the last update
    int allowedConnections() const { return std::min(ctl.target(), ctl.ceiling()); }
    void resetControl(bool adaptive);
    void updateControl(Clock::time_point now);

    // ---- events ----
    Clock::time_point lastEvent{}, lastFlush{};

    // ---- post-processing (checksum, extraction), shown as the "Extracting" phase ----
    std::deque<AnyPostStep> post;
    ExtractInfo extract;
};

}  // namespace fdl

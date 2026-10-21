#pragma once
// A transfer is one kind of download - a file fetched in byte-range segments, an HLS
// playlist, ... It decides *what* to request and *where the bytes go*; the engine decides
// *when* it runs and the RequestPool does the HTTP. Everything runs on the network thread,
// except the blocking start-up work (probe, playlist), which a transfer submits to the
// engine's probe threads; its result comes back through TaskEvents::deliver.
//
// A transfer type is any class satisfying the Transfer concept below; the engine holds them
// in a std::variant (AnyTransfer, Transfers.hpp) and calls them with std::visit - no virtual
// functions. Adding a kind of download means writing such a class and adding it to AnyTransfer
// and makeTransfer().
//
// Lifecycle, driven by the engine:
//   begin()           submit the start-up work (probe / playlist) to the probe threads;
//                     its result prepares the files, then events.prepared() (or failed())
//   fill()            start requests, up to task.allowedConnections()
//   onData/onDone     a request's data / its end (from the RequestPool)
//   events.transferred()  every byte is queued for disk: the engine finishes the download
#include <chrono>
#include <concepts>
#include <cstdint>
#include <filesystem>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include "fdl/model/Download.hpp"

namespace fdl {

class IoQueue;
class RequestPool;
class TaskEvents;
class WorkerPool;
struct Request;
struct Settings;
struct Task;

// What a transfer may use; one per engine.
struct TransferContext {
    RequestPool& requests;
    IoQueue& io;
    const Settings& settings;
    WorkerPool& probes;   // for blocking start-up work
    TaskEvents& events;   // to report to the engine
};

template <class T>
concept Transfer = requires(T& t, const T& ct, Request& r, const char* data, std::size_t len, CURLcode rc,
                            DownloadInfo& info, std::chrono::steady_clock::time_point now) {
    // ---- starting (state Probing) ----
    { t.begin() } -> std::same_as<void>;
    // ---- downloading ----
    { t.fill() } -> std::same_as<void>;
    // len (all taken), less (stop this request) or CURL_WRITEFUNC_PAUSE (after
    // RequestPool::pauseForDisk: the disk lane is full)
    { t.onData(r, data, len) } -> std::same_as<std::size_t>;
    { t.onDone(r, rc) } -> std::same_as<void>;  // must release the request
    { t.sample(now) } -> std::same_as<void>;    // per-request speed meters
    { t.resetMeters() } -> std::same_as<void>;
    { t.clearRetries() } -> std::same_as<void>;  // a failed download is resumed
    { t.stop() } -> std::same_as<void>;          // release all requests
    { t.forget() } -> std::same_as<void>;        // the next begin() starts from scratch
    // ---- reporting ----
    { ct.downloaded() } -> std::same_as<std::int64_t>;
    { ct.activeRequests() } -> std::same_as<int>;
    { ct.resumable() } -> std::same_as<bool>;
    { ct.describe(info) } -> std::same_as<void>;  // size, progress, segments, connections
    // ---- resume data and finishing ----
    { ct.resumeRecord() } -> std::same_as<nlohmann::json>;  // this transfer's part of the sidecar
    { t.resumeRecordQueued() } -> std::same_as<void>;      // the sidecar is queued (after the data)
    { ct.finalSize() } -> std::same_as<std::int64_t>;      // the file's length, -1 unknown
    { ct.scratchDir() } -> std::same_as<std::filesystem::path>;  // removed when finished/deleted
};

// Common members of the transfer classes (no virtual functions).
class TransferBase {
public:
    using Clock = std::chrono::steady_clock;
    TransferBase(Task& task, TransferContext& ctx) : task_(task), ctx_(ctx) {}
    TransferBase(const TransferBase&) = delete;
    TransferBase& operator=(const TransferBase&) = delete;

protected:
    ~TransferBase() = default;
    RequestPool& pool() const { return ctx_.requests; }
    Task& task_;
    TransferContext& ctx_;
};

}  // namespace fdl

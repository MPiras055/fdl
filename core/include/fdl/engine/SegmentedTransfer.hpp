#pragma once
// A file over HTTP(S)/FTP, fetched in byte-range segments over several connections when the
// server allows ranges (docs/ENGINE.md §12):
//  * the probe (HEAD / "Range: bytes=0-0") gives the size and range support;
//  * the file is preallocated as <name>.part and split into equal segments;
//  * a free connection takes half of the largest remaining segment (dynamic splitting);
//  * data goes straight to its offset through the disk lane; the sidecar stores the
//    segment table for resuming.
#include <vector>

#include "fdl/engine/Transfer.hpp"
#include "fdl/model/Segment.hpp"
#include "fdl/net/Probe.hpp"
#include "fdl/util/SpeedMeter.hpp"

namespace fdl {

class SegmentedTransfer final : public TransferBase {
public:
    using TransferBase::TransferBase;
    ~SegmentedTransfer();

    void begin();
    void onProbed(const ProbeResult& p);  // the probe's result, on the network thread
    void fill();
    std::size_t onData(Request& r, const char* data, std::size_t len);
    void onDone(Request& r, CURLcode rc);
    void sample(Clock::time_point now);
    void resetMeters();
    void clearRetries();
    void stop();
    void forget();
    std::int64_t downloaded() const;
    int activeRequests() const;
    bool resumable() const { return info_.resumable; }
    void describe(DownloadInfo& info) const;
    nlohmann::json resumeRecord() const;
    void resumeRecordQueued() {}
    std::int64_t finalSize() const { return info_.size; }
    std::filesystem::path scratchDir() const { return {}; }

private:
    void prepare(const ProbeResult& p);
    bool loadResume(const ProbeResult& p);
    bool startRequest(std::size_t i);
    void resizeSlots();  // keeps the per-segment vectors as long as segs_
    bool allComplete() const;

    ProbeResult info_;
    bool http_ = true;
    std::vector<Segment> segs_;
    // per segment:
    std::vector<Request*> reqs_;  // nullptr when idle
    std::vector<int> retries_;
    std::vector<Clock::time_point> retryAt_;
    std::vector<SpeedMeter> meters_;  // per-connection speed
};

}  // namespace fdl

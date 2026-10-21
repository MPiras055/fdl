#pragma once
// Progress reporting: the last DownloadInfo of each download (for snapshot()) and the
// event callback. publish() runs on the engine thread and calls the callback there; the
// rest may be called from any thread.
#include <functional>
#include <map>
#include <mutex>
#include <vector>

#include "fdl/model/Download.hpp"

namespace fdl {

class Reporter {
public:
    using EventFn = std::function<void(const DownloadInfo&)>;

    void setCallback(EventFn fn);
    void publish(const DownloadInfo& info);
    void erase(DownloadId id);
    std::vector<DownloadInfo> snapshot() const;

private:
    mutable std::mutex m_;
    std::map<DownloadId, DownloadInfo> infos_;
    EventFn fn_;
};

}  // namespace fdl

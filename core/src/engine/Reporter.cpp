#include "fdl/engine/Reporter.hpp"

namespace fdl {

void Reporter::setCallback(EventFn fn) {
    std::lock_guard lk(m_);
    fn_ = std::move(fn);
}

void Reporter::publish(const DownloadInfo& info) {
    EventFn fn;
    {
        std::lock_guard lk(m_);
        infos_[info.id] = info;
        fn = fn_;
    }
    if (fn) fn(info);  // outside the lock: the callback may call snapshot()
}

void Reporter::erase(DownloadId id) {
    std::lock_guard lk(m_);
    infos_.erase(id);
}

std::vector<DownloadInfo> Reporter::snapshot() const {
    std::lock_guard lk(m_);
    std::vector<DownloadInfo> v;
    v.reserve(infos_.size());
    for (const auto& [id, i] : infos_) v.push_back(i);
    return v;
}

}  // namespace fdl

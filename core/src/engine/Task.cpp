#include "fdl/engine/Task.hpp"

namespace fdl {

Task::Task(DownloadRequest request, IoQueue& io)
    : req(std::move(request)),
      file(std::make_shared<File>()),
      ioFailed(std::make_shared<std::atomic<bool>>(false)),
      lane(io, req.id, file, ioFailed) {}

void Task::freshFile(IoQueue& io) {
    file = std::make_shared<File>();
    freshFailureFlag(io);
}

void Task::freshFailureFlag(IoQueue& io) {
    ioFailed = std::make_shared<std::atomic<bool>>(false);
    lane = LaneWriter(io, req.id, file, ioFailed);
}

void Task::resetControl(bool adaptive) {
    int start = adaptive ? std::min(4, maxConns) : maxConns;
    ctl = ConnectionController(maxConns, start);
    ctlStart = lastControl = Clock::now();
    ctlBytes = visit([](const auto& t) { return t.downloaded(); });
    ctlErrors = 0;
}

void Task::updateControl(Clock::time_point now) {
    double dt = std::chrono::duration<double>(now - lastControl).count();
    auto bytes = visit([](const auto& t) { return t.downloaded(); });
    ctl.update(static_cast<double>(bytes - ctlBytes) / dt, ctlErrors, visit([](const auto& t) { return t.activeRequests(); }),
               std::chrono::duration<double>(now - ctlStart).count());
    ctlBytes = bytes;
    ctlErrors = 0;
    lastControl = now;
    dirty = true;
}

}  // namespace fdl

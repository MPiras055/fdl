#pragma once
// How transfers and post-processing steps report to the engine (implemented in Engine.cpp).
// Everything except deliver() must be called on the network thread.
#include <cstdint>
#include <functional>
#include <string>

#include "fdl/model/Download.hpp"

namespace fdl {

class EngineCore;
struct Task;

class TaskEvents {
public:
    explicit TaskEvents(EngineCore& core) : core_(core) {}

    void prepared(Task& t);                   // files ready: start downloading
    void transferred(Task& t);                // all data received: finish
    void failed(Task& t, std::string error);  // stop, keep resume data, Failed
    void completedEmpty(Task& t);             // nothing to transfer, the file is in place
    void stepDone(Task& t);                   // the running post-processing step's work ended

    // From any thread (a probe or post thread): runs `fn` on the network thread with the
    // task - if it still exists and hasn't been stopped since `generation` (so the result of
    // a probe that finished after a pause is dropped).
    void deliver(DownloadId id, std::uint64_t generation, std::function<void(Task&)> fn);

private:
    EngineCore& core_;
};

}  // namespace fdl

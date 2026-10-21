#pragma once
// Which downloads run: at most settings.maxConcurrent active (probing or downloading),
// oldest first; outside the schedule's time window, none (running ones go back to the queue).
#include <map>
#include <memory>
#include <vector>

#include "fdl/model/Download.hpp"
#include "fdl/model/Settings.hpp"

namespace fdl {

struct Task;

struct ScheduleDecision {
    std::vector<Task*> start;     // queued, and a slot is free
    std::vector<Task*> sendBack;  // running outside the time window: back to Queued
};

ScheduleDecision schedule(const std::map<DownloadId, std::unique_ptr<Task>>& tasks, const Settings& settings);

}  // namespace fdl

#include "fdl/engine/Scheduler.hpp"

#include <algorithm>

#include "fdl/engine/Task.hpp"

namespace fdl {

ScheduleDecision schedule(const std::map<DownloadId, std::unique_ptr<Task>>& tasks, const Settings& settings) {
    ScheduleDecision d;
    auto running = [](const Task& t) { return t.state == State::Probing || t.state == State::Downloading; };
    if (!settings.schedule.allowsNow()) {
        for (const auto& [id, t] : tasks)
            if (running(*t)) d.sendBack.push_back(t.get());
        return d;
    }
    int active = static_cast<int>(std::count_if(tasks.begin(), tasks.end(), [&](const auto& e) { return running(*e.second); }));
    for (const auto& [id, t] : tasks) {  // ordered by id = queue order
        if (active >= std::max(1, settings.maxConcurrent)) break;
        if (t->state != State::Queued) continue;
        d.start.push_back(t.get());
        ++active;
    }
    return d;
}

}  // namespace fdl

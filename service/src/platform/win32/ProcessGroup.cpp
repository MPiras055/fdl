#include "fdl/service/platform/ProcessGroup.hpp"

namespace fdl::platform {

// Windows has no POSIX process groups. QProcess::kill() still stops yt-dlp itself; a job
// object would be the way to take its ffmpeg along (see ROADMAP).
void startInOwnGroup(QProcess&) {}
void signalGroup(qint64, Stop) {}
bool groupRunsMediaTools(qint64) { return false; }

}  // namespace fdl::platform

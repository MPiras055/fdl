#pragma once
// Process groups for external tools: yt-dlp starts ffmpeg, and stopping only yt-dlp would
// leave that ffmpeg running (still writing the file), so they are stopped as a group.
// Implemented in platform/posix/ProcessGroup.cpp (+ linux/ or macos/ProcessGroupExtras.cpp)
// and platform/win32/ProcessGroup.cpp.
#include <QtGlobal>

class QProcess;

namespace fdl::platform {

enum class Stop { Gently, Now };  // POSIX: SIGTERM / SIGKILL

// `proc` will start as the leader of a new process group (its pid = the group id). On
// Linux it is also terminated if fdl-gui dies.
void startInOwnGroup(QProcess& proc);

// Signals every process in the group. No-op where groups aren't supported.
void signalGroup(qint64 pgid, Stop how);

// Whether the group still contains yt-dlp or ffmpeg (process ids get reused, so a recorded
// group from a crashed session must be verified before killing it). False if unknown.
bool groupRunsMediaTools(qint64 pgid);

}  // namespace fdl::platform

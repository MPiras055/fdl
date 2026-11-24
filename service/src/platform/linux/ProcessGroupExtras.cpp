#include <QDir>
#include <QFile>

#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>

#include "fdl/service/platform/ProcessGroup.hpp"
#include "fdl/service/platform/posix/ProcessGroupExtras.hpp"

namespace fdl::platform {

void childSetupExtras() {
    // If fdl-gui crashes, take the tool down too instead of leaving it racing the restarted job.
    ::prctl(PR_SET_PDEATHSIG, SIGTERM);
}

bool groupRunsMediaTools(qint64 pgid) {
    for (const auto& pid : QDir(QStringLiteral("/proc")).entryList(QDir::Dirs)) {
        if (::getpgid(pid.toInt()) != pgid) continue;
        QFile cmd(QStringLiteral("/proc/%1/cmdline").arg(pid));
        if (!cmd.open(QIODevice::ReadOnly)) continue;
        auto c = cmd.readAll();
        if (c.contains("yt-dlp") || c.contains("ffmpeg")) return true;
    }
    return false;
}

}  // namespace fdl::platform

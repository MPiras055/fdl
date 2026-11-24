#include "fdl/service/platform/ProcessGroup.hpp"

#include <QProcess>

#include <csignal>
#include <unistd.h>

#include "fdl/service/platform/posix/ProcessGroupExtras.hpp"

namespace fdl::platform {

void startInOwnGroup(QProcess& proc) {
    proc.setChildProcessModifier([] {
        ::setpgid(0, 0);
        childSetupExtras();
    });
}

void signalGroup(qint64 pgid, Stop how) {
    if (pgid > 0) ::kill(static_cast<pid_t>(-pgid), how == Stop::Now ? SIGKILL : SIGTERM);
}

}  // namespace fdl::platform

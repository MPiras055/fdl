#pragma once
// Shared by fdl-daemon, fdl-gui and fdl-host: the name of the daemon's local socket.
// One JSON object per line in both directions, see Server.hpp for the messages.
#include <QString>
#include <QtGlobal>

namespace fdl {

inline QString ipcServerName() {
    QString user = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME"));
    return user.isEmpty() ? QStringLiteral("fdl-daemon") : QStringLiteral("fdl-daemon-") + user;
}

}  // namespace fdl

#pragma once
// Shared by fdl-gui and fdl-host: name of the single-instance QLocalServer.
// Messages are newline-delimited JSON objects:
//   {"type":"add","url":...,"referrer":...,"cookies":...,"userAgent":...,"fileName":...,"headers":[...],"silent":false}
//   {"type":"show"}
#include <QString>
#include <QtGlobal>

namespace fdl {

inline QString ipcServerName() {
    QString user = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME"));
    return user.isEmpty() ? QStringLiteral("fdl-gui") : QStringLiteral("fdl-gui-") + user;
}

}  // namespace fdl

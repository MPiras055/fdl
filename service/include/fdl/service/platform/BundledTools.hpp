#pragma once
// yt-dlp and ffmpeg that the installer put in <install dir>/tools (Windows installer, the Linux
// release) are found by every program that looks them up on PATH, and by the programs those
// start (yt-dlp calls ffmpeg). So: put that folder at the end of this process's PATH, once, at
// start-up. At the end: a copy the person installed themselves still wins.
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>

namespace fdl::platform {

inline void addBundledToolsToPath() {
    const QString tools = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tools"));
    if (!QDir(tools).exists()) return;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    QByteArray path = qgetenv("PATH");
    if (!path.isEmpty()) path += sep;
    qputenv("PATH", path + QDir::toNativeSeparators(tools).toLocal8Bit());
}

}  // namespace fdl::platform

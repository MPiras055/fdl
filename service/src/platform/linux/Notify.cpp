#include "fdl/service/platform/Notify.hpp"

#include <QProcess>
#include <QStandardPaths>

namespace fdl::platform {

void desktopNotify(const QString& title, const QString& text) {
    static const QString exe = QStandardPaths::findExecutable(QStringLiteral("notify-send"));
    if (exe.isEmpty()) return;
    QProcess::startDetached(exe, {QStringLiteral("-a"), QStringLiteral("fdl"), QStringLiteral("-i"),
                                  QStringLiteral("folder-download"), title, text});
}

void openPath(const QString& path) {
    static const QString exe = QStandardPaths::findExecutable(QStringLiteral("xdg-open"));
    if (!exe.isEmpty()) QProcess::startDetached(exe, {path});
}

}  // namespace fdl::platform

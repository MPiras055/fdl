#include "fdl/service/platform/Notify.hpp"

#include <QProcess>

namespace fdl::platform {

namespace {
QString quoted(QString s) { return QLatin1Char('"') + s.replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('"'), QLatin1String("\\\"")) + QLatin1Char('"'); }
}  // namespace

void desktopNotify(const QString& title, const QString& text) {
    QProcess::startDetached(QStringLiteral("osascript"),
                            {QStringLiteral("-e"), QStringLiteral("display notification %1 with title %2").arg(quoted(text), quoted(title))});
}

void openPath(const QString& path) { QProcess::startDetached(QStringLiteral("open"), {path}); }

void showInFolder(const QString& file) { QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), file}); }

}  // namespace fdl::platform

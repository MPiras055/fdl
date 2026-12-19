#include "fdl/service/platform/Notify.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QProcess>
#include <QUrl>
#include <QStandardPaths>

namespace fdl::platform {

namespace {
// A start-up notification id inherited from whatever launched fdl names a launch that finished
// long ago. Passed on to the file manager, the desktop waits for it forever: the busy cursor that
// stayed while a file manager window was open. Children get a clean environment.
QProcessEnvironment cleanEnv() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("DESKTOP_STARTUP_ID"));
    env.remove(QStringLiteral("XDG_ACTIVATION_TOKEN"));
    return env;
}

void spawn(const QString& exe, const QStringList& args) {
    auto* p = new QProcess(qApp);
    p->setProcessEnvironment(cleanEnv());
    QObject::connect(p, &QProcess::finished, p, &QObject::deleteLater);
    QObject::connect(p, &QProcess::errorOccurred, p, &QObject::deleteLater);
    p->start(exe, args);
}
}  // namespace

void desktopNotify(const QString& title, const QString& text) {
    static const QString exe = QStandardPaths::findExecutable(QStringLiteral("notify-send"));
    if (exe.isEmpty()) return;
    spawn(exe, {QStringLiteral("-a"), QStringLiteral("fdl"), QStringLiteral("-i"),
                QStringLiteral("folder-download"), title, text});
}

void openPath(const QString& path) {
    static const QString exe = QStandardPaths::findExecutable(QStringLiteral("xdg-open"));
    if (!exe.isEmpty()) spawn(exe, {path});
}

void showInFolder(const QString& file) {
    const QFileInfo fi(file);
    if (!fi.exists()) return openPath(fi.absolutePath());
    // The file-manager D-Bus interface that Nautilus, Dolphin, Nemo, Thunar and others implement:
    // it is what makes the file appear selected. `gdbus` ships with glib, `dbus-send` with dbus.
    const QString uri = QUrl::fromLocalFile(fi.absoluteFilePath()).toString(QUrl::FullyEncoded);
    const QString gdbus = QStandardPaths::findExecutable(QStringLiteral("gdbus"));
    const QString dbusSend = QStandardPaths::findExecutable(QStringLiteral("dbus-send"));
    QStringList args;
    QString exe;
    if (!gdbus.isEmpty()) {
        exe = gdbus;
        args = {QStringLiteral("call"), QStringLiteral("--session"), QStringLiteral("--timeout"), QStringLiteral("2"),
                QStringLiteral("--dest"), QStringLiteral("org.freedesktop.FileManager1"),
                QStringLiteral("--object-path"), QStringLiteral("/org/freedesktop/FileManager1"),
                QStringLiteral("--method"), QStringLiteral("org.freedesktop.FileManager1.ShowItems"),
                QStringLiteral("['%1']").arg(uri), QStringLiteral("''")};
    } else if (!dbusSend.isEmpty()) {
        exe = dbusSend;
        args = {QStringLiteral("--session"), QStringLiteral("--print-reply=literal"), QStringLiteral("--dest=org.freedesktop.FileManager1"),
                QStringLiteral("/org/freedesktop/FileManager1"), QStringLiteral("org.freedesktop.FileManager1.ShowItems"),
                QStringLiteral("array:string:%1").arg(uri), QStringLiteral("string:")};
    }
    if (!exe.isEmpty()) {
        // Asynchronous: the engine keeps working while the file manager answers. No answer or an
        // error means no file-manager service: fall back to opening the folder.
        auto* p = new QProcess(qApp);
        p->setProcessEnvironment(cleanEnv());
        const QString folder = fi.absolutePath();
        QObject::connect(p, &QProcess::finished, p, [p, folder](int code, QProcess::ExitStatus st) {
            if (code != 0 || st != QProcess::NormalExit) openPath(folder);
            p->deleteLater();
        });
        QObject::connect(p, &QProcess::errorOccurred, p, [p, folder](QProcess::ProcessError) {
            openPath(folder);
            p->deleteLater();
        });
        p->start(exe, args);
        return;
    }
    openPath(fi.absolutePath());  // no file manager service: at least the folder
}

}  // namespace fdl::platform

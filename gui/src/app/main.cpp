#if defined(__linux__) && __has_include(<malloc.h>)
#include <malloc.h>
#endif
#include <QApplication>
#include <QCommandLineParser>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QStyle>
#include <QSystemTrayIcon>

#include "fdl/gui/media/Cookies.hpp"
#include "fdl/gui/app/Ipc.hpp"
#include "fdl/gui/media/YtdlpJob.hpp"
#include "fdl/gui/app/MainWindow.hpp"
#include "fdl/model/Settings.hpp"
#include "fdl/gui/platform/QuitOnSignal.hpp"
#include "fdl/gui/ui/Theme.hpp"


namespace {


// Hands our arguments to the running instance. Returns false if there is none.
bool forwardToRunningInstance(const QStringList& urls) {
    QLocalSocket sock;
    sock.connectToServer(fdl::ipcServerName());
    if (!sock.waitForConnected(500)) return false;
    auto send = [&](const QJsonObject& o) {
        sock.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
    };
    if (urls.isEmpty()) send({{"type", "show"}});
    for (const auto& u : urls) send({{"type", "add"}, {"url", u}});
    sock.flush();
    sock.waitForBytesWritten(1000);
    sock.waitForReadyRead(1000);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(__linux__) && defined(M_ARENA_MAX)
    // One malloc arena per thread is glibc's default: with a dozen worker threads that means
    // memory that is freed but never handed back. Two arenas are plenty for this workload.
    mallopt(M_ARENA_MAX, 2);
#endif
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("fdl"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QApplication::setDesktopFileName(QStringLiteral("fdl"));
    QApplication::setWindowIcon(QIcon::fromTheme(QStringLiteral("folder-download"),
                                                 app.style()->standardIcon(QStyle::SP_ArrowDown)));

    QCommandLineParser cli;
    cli.setApplicationDescription(QStringLiteral("fdl download manager"));
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption trayOpt(QStringLiteral("tray"), QStringLiteral("Start hidden in the system tray."));
    cli.addOption(trayOpt);
    cli.addPositionalArgument(QStringLiteral("urls"), QStringLiteral("URLs to download."), QStringLiteral("[urls...]"));
    cli.process(app);

    if (forwardToRunningInstance(cli.positionalArguments())) return 0;
    fdl::removeStaleCookieFiles();
    fdl::YtdlpJob::cleanupOrphans();
    fdl::platform::quitOnTerminationSignals(app);

    auto* server = new QLocalServer(&app);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!server->listen(fdl::ipcServerName())) {
        QLocalServer::removeServer(fdl::ipcServerName());  // stale socket from a crash
        server->listen(fdl::ipcServerName());
    }

    std::unique_ptr<fdl::Store> store;
    try {
        store = std::make_unique<fdl::Store>(fdl::configDir() / "fdl.db");
    } catch (const std::exception& e) {
        QMessageBox::critical(nullptr, QStringLiteral("fdl"), QString::fromUtf8(e.what()));
        return 1;
    }

    fdl::MainWindow w(std::move(store));
    w.listen(server);
    QApplication::setQuitOnLastWindowClosed(false);
    QObject::connect(&app, &QApplication::lastWindowClosed, &app, [&] {
        if (!QSystemTrayIcon::isSystemTrayAvailable()) app.quit();
    });
    if (!cli.isSet(trayOpt) || !QSystemTrayIcon::isSystemTrayAvailable()) w.show();
    for (const auto& u : cli.positionalArguments()) w.handleMessage({{"type", "add"}, {"url", u}});
    return app.exec();
}

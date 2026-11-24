#if defined(__linux__) && __has_include(<malloc.h>)
#include <malloc.h>
#endif
#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QStyle>
#include <QTimer>

#include "fdl/gui/app/Client.hpp"
#include "fdl/gui/app/MainWindow.hpp"
#include "fdl/service/platform/QuitOnSignal.hpp"

int main(int argc, char** argv) {
#if defined(__linux__) && defined(M_ARENA_MAX)
    mallopt(M_ARENA_MAX, 2);  // fewer malloc arenas: memory that is freed goes back sooner
#endif
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("fdl"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QApplication::setDesktopFileName(QStringLiteral("fdl"));
    QApplication::setWindowIcon(QIcon::fromTheme(QStringLiteral("folder-download"),
                                                 app.style()->standardIcon(QStyle::SP_ArrowDown)));

    QCommandLineParser cli;
    cli.setApplicationDescription(QStringLiteral("fdl download manager window"));
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption trayOpt(QStringLiteral("tray"),
                               QStringLiteral("Background helper: no window; show the daemon's questions and quit when done."));
    cli.addOption(trayOpt);
    QCommandLineOption shotOpt(QStringLiteral("screenshot"),
                               QStringLiteral("Developer: save <base>-main.png and <base>-progress.png, then quit."),
                               QStringLiteral("base"));
    cli.addOption(shotOpt);
    cli.addPositionalArgument(QStringLiteral("urls"), QStringLiteral("URLs to download."), QStringLiteral("[urls...]"));
    cli.process(app);
    const bool helper = cli.isSet(trayOpt);
    fdl::platform::quitOnTerminationSignals(app);

    // The window is a view of fdl-daemon, which does the downloading (and is started if needed).
    fdl::Client client;
    switch (client.start(true)) {
    case fdl::Client::Start::WindowOpen:  // the open window was asked to show itself
        for (const auto& u : cli.positionalArguments())
            fdl::Client::oneShot({{"type", "add"}, {"url", u.toStdString()}, {"source", "window"}});
        return 0;
    case fdl::Client::Start::Failed:
        QMessageBox::critical(nullptr, QStringLiteral("fdl"), QObject::tr("Cannot start or reach the download engine (fdl-daemon)."));
        return 1;
    case fdl::Client::Start::Connected: break;
    }

    fdl::MainWindow w(client, helper);
    QApplication::setQuitOnLastWindowClosed(false);
    if (!helper) w.show();
    for (const auto& u : cli.positionalArguments()) client.addUrl(u);
    if (cli.isSet(shotOpt)) {
        QTimer::singleShot(3000, &w, [&w, &app, base = cli.value(shotOpt)] {
            w.saveScreenshots(base);
            app.quit();
        });
    }
    return app.exec();
}

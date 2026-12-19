// fdl-daemon: the engine, the database and the smart-download logic, no windows. The browser
// host and the window talk to it over a local socket (see service/Server.hpp).
#if defined(__linux__) && __has_include(<malloc.h>)
#include <malloc.h>
#endif
#include <QCoreApplication>
#include <QDir>
#include <QLockFile>

#include <cstdio>

#include "fdl/model/Settings.hpp"
#include "fdl/service/Server.hpp"
#include "fdl/service/Service.hpp"
#include "fdl/service/media/Cookies.hpp"
#include "fdl/service/media/YtdlpJob.hpp"
#include "fdl/service/platform/BundledTools.hpp"
#include "fdl/service/platform/QuitOnSignal.hpp"

int main(int argc, char** argv) {
#if defined(__linux__) && defined(M_ARENA_MAX)
    mallopt(M_ARENA_MAX, 2);  // a dozen worker threads don't need a dozen malloc arenas
#endif
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("fdl"));
    fdl::platform::addBundledToolsToPath();
    QCoreApplication::setApplicationVersion(QStringLiteral(FDL_VERSION));

    // One daemon per user. Checked before anything is opened: a second engine on the same
    // database would resume the same downloads again.
    std::filesystem::create_directories(fdl::configDir());
    QLockFile lock(QString::fromStdString((fdl::configDir() / "fdl-daemon.lock").string()));
    lock.setStaleLockTime(0);  // the lock is released with the process; never treat it as stale by age
    if (!lock.tryLock(0)) return 0;  // already running

    std::unique_ptr<fdl::Store> store;
    try {
        store = std::make_unique<fdl::Store>(fdl::configDir() / "fdl.db");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "fdl-daemon: %s\n", e.what());
        return 1;
    }

    fdl::Service service(std::move(store));
    fdl::Server server(service);
    if (!server.listen()) return 1;  // the socket name is taken by something else
    fdl::removeStaleCookieFiles();
    fdl::YtdlpJob::cleanupOrphans();
    fdl::platform::quitOnTerminationSignals(app);
    return app.exec();
}

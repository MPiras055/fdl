#pragma once
// SIGTERM/SIGINT (logout, kill, Ctrl-C) -> a normal Qt shutdown, so downloads save their
// state and temporary files are cleaned up. platform/posix/QuitOnSignal.cpp;
// platform/win32/QuitOnSignal.cpp (Windows closes GUI apps through window messages).
class QCoreApplication;

namespace fdl::platform {

void quitOnTerminationSignals(QCoreApplication& app);

}  // namespace fdl::platform

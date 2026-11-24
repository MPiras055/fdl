#include "fdl/service/platform/Notify.hpp"

namespace fdl::platform {

// TODO: a toast (needs the window shell integration); until then the window's tray icon tells.
void desktopNotify(const QString&, const QString&) {}

// TODO: ShellExecuteW (needs <shellapi.h>); `cmd /c start` would do for a first version.
void openPath(const QString&) {}

}  // namespace fdl::platform

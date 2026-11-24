#pragma once
// Desktop integration for a process that has no window or tray icon (the daemon): a
// notification, and opening a file or folder.
// platform/linux/Notify.cpp (notify-send), platform/macos/Notify.cpp (osascript),
// platform/win32/Notify.cpp (nothing yet).
#include <QString>

namespace fdl::platform {

void desktopNotify(const QString& title, const QString& text);

// Opens a file or folder with the desktop's default program (xdg-open, open, ShellExecute).
void openPath(const QString& path);

}  // namespace fdl::platform

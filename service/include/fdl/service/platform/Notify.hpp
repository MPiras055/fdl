#pragma once
// Desktop integration for a process that has no window or tray icon (the daemon): a
// notification, and opening a file or folder.
// platform/linux/Notify.cpp (notify-send), platform/macos/Notify.cpp (osascript),
// platform/win32/Notify.cpp (PowerShell toast, ShellExecute, explorer /select).
#include <QString>

namespace fdl::platform {

void desktopNotify(const QString& title, const QString& text);

// Opens a file or folder with the desktop's default program (xdg-open, open, ShellExecute).
void openPath(const QString& path);

// Opens the file manager on the file's folder with the file selected where the system can
// (FileManager1 over D-Bus, `open -R`, `explorer /select`); else just the folder.
void showInFolder(const QString& file);

}  // namespace fdl::platform

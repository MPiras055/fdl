#include "fdl/service/platform/Notify.hpp"

#include <QDir>
#include <QProcess>
#include <QProcessEnvironment>

#include <windows.h>
#include <shellapi.h>

namespace fdl::platform {

// A toast through PowerShell's WinRT access (nothing to install). The text travels in
// environment variables, never inside the script, so it cannot be mistaken for code.
void desktopNotify(const QString& title, const QString& text) {
    static const QString script = QStringLiteral(
        "[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime] | Out-Null;"
        "$x = [Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent('ToastText02');"
        "$n = $x.GetElementsByTagName('text');"
        "$n.Item(0).AppendChild($x.CreateTextNode($env:FDL_TOAST_TITLE)) | Out-Null;"
        "$n.Item(1).AppendChild($x.CreateTextNode($env:FDL_TOAST_TEXT)) | Out-Null;"
        "$t = [Windows.UI.Notifications.ToastNotification]::new($x);"
        "[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier('fdl').Show($t)");
    QProcess p;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("FDL_TOAST_TITLE"), title);
    env.insert(QStringLiteral("FDL_TOAST_TEXT"), text);
    p.setProcessEnvironment(env);
    p.setProgram(QStringLiteral("powershell.exe"));
    p.setArguments({QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"),
                    QStringLiteral("-Command"), script});
    p.startDetached();
}

void openPath(const QString& path) {
    const std::wstring w = QDir::toNativeSeparators(path).toStdWString();
    ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void showInFolder(const QString& file) {
    // explorer wants /select,"<path>" as one argument, quotes included: Qt must not re-quote it.
    QProcess p;
    p.setProgram(QStringLiteral("explorer.exe"));
    p.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(file)));
    p.startDetached();
}

}  // namespace fdl::platform

#pragma once
#include <QString>

class QApplication;

namespace fdl {

// The application's look: Fusion with a flat, rounded stylesheet. `mode`: "light", "dark" or
// "system" (follows the desktop, also when it switches while we run - including GNOME
// without a Qt platform theme, where Qt itself can't tell). Widgets pick up variants
// through dynamic properties: "primary" (accent button), "heading", "muted", "card",
// "statValue".
void applyTheme(QApplication& app, const QString& mode = QStringLiteral("system"));

}  // namespace fdl

#pragma once
#include <QColor>
#include <QString>

class QApplication;

namespace fdl {

// The colours of the current look, for widgets that paint themselves. The roles follow one
// tonal ladder: window (the canvas) < side < base (cards) < alt (wells, tracks); text,
// muted for secondary text; border for hairlines. Status colours are fixed and never follow
// the accent; `spectrum` is for telling connections apart (connection n = spectrum[n % 8]).
struct Tokens {
    bool dark = true;
    QColor window, side, base, alt, hover, border, text, muted;
    QColor accent, accentText, accentSoft;  // accentSoft: the accent at ~16 % for selections
    QColor success, warning, danger, info, neutral;
    QColor spectrum[8];
};

// The look in use right now (changes with applyTheme).
const Tokens& tokens();
// A colour with the given opacity (0..1).
QColor withAlpha(QColor c, double alpha);

// The application's look: Fusion with a flat, rounded stylesheet. `mode`: "light", "dark" or
// "system" (follows the desktop, also when it switches while we run - including GNOME
// without a Qt platform theme, where Qt itself can't tell). `accent`: "blue", "violet",
// "cyan", "emerald", "amber", "rose" or "graphite". Widgets pick up variants through
// dynamic properties: "primary" (accent button), "heading", "muted", "card", "statValue",
// "section" (small caps label), "chip".
void applyTheme(QApplication& app, const QString& mode = QStringLiteral("system"),
                const QString& accent = QStringLiteral("blue"));

}  // namespace fdl

#include "fdl/gui/ui/Theme.hpp"

#include <QApplication>
#include <QFont>
#include <QGuiApplication>
#include <QDir>
#include <QFile>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPen>
#include <QPixmap>
#include <QStandardPaths>
#include <QProcess>
#include <QStyleHints>

namespace fdl {

namespace {

Tokens g_tokens;

struct AccentDef {
    const char *name, *darkText, *darkSolid, *darkOn, *lightText, *lightSolid, *lightOn;
};
constexpr AccentDef kAccents[] = {
    {"blue", "#6ea4ff", "#3f7cf0", "#ffffff", "#2f6fed", "#2f6fed", "#ffffff"},
    {"violet", "#8e8cff", "#6461f2", "#ffffff", "#4f4be0", "#5653ea", "#ffffff"},
    {"cyan", "#4fd3ee", "#36c5e6", "#03141b", "#0a7899", "#0b7fa0", "#ffffff"},
    {"emerald", "#46d99c", "#2fc489", "#04150e", "#087f53", "#087f53", "#ffffff"},
    {"amber", "#f5bd55", "#f2b54a", "#1a1203", "#a35f00", "#a86200", "#ffffff"},
    {"rose", "#ff8aa5", "#d03a64", "#ffffff", "#c42d58", "#cf3760", "#ffffff"},
    {"graphite", "#d6d9e2", "#e6e8ee", "#111318", "#2b2f38", "#1f2229", "#ffffff"},
};

Tokens makeTokens(bool dark, const QString& accent) {
    Tokens t;
    t.dark = dark;
    const AccentDef* def = &kAccents[0];
    for (const auto& a : kAccents)
        if (accent == QLatin1String(a.name)) def = &a;
    if (dark) {
        t.window = "#0b0c10";
        t.side = "#101218";
        t.base = "#161821";
        t.alt = "#1d2029";
        t.hover = "#232733";
        t.border = "#272b37";
        t.text = "#eceef4";
        t.muted = "#a3a7b5";
        t.accent = def->darkSolid;  // fills (buttons, bars)
        t.accentText = def->darkOn;
        t.success = "#3dd68c";
        t.warning = "#f5b544";
        t.danger = "#ff6b6b";
        t.info = "#5cc8f0";
        t.neutral = "#8a8fa0";
        const char* sp[] = {"#8b7bff", "#6a8cff", "#46a8ff", "#2fcbe6", "#2ed3a9", "#7ad66a", "#f2c14e", "#ff7f8f"};
        for (int i = 0; i < 8; ++i) t.spectrum[i] = sp[i];
        t.accentSoft = withAlpha(QColor(def->darkText), 0.16);
    } else {
        t.window = "#e8eaf0";
        t.side = "#f2f3f8";
        t.base = "#ffffff";
        t.alt = "#eef0f5";
        t.hover = "#e4e7ef";
        t.border = "#d2d6e0";
        t.text = "#111318";
        t.muted = "#4a4f5c";
        t.accent = def->lightSolid;
        t.accentText = def->lightOn;
        t.success = "#0a7d50";
        t.warning = "#9a5800";
        t.danger = "#c42f35";
        t.info = "#0a70a0";
        t.neutral = "#646979";
        const char* sp[] = {"#6d5ae6", "#4b6fe6", "#2b86e0", "#0f9ab8", "#14a082", "#4fa83e", "#c9951a", "#e0506a"};
        for (int i = 0; i < 8; ++i) t.spectrum[i] = sp[i];
        t.accentSoft = withAlpha(QColor(def->lightText), 0.12);
    }
    return t;
}

// Style sheets can't draw check marks or spin arrows, only point at an image: these are drawn
// once per colour into the cache folder (a 2x bitmap, so they stay sharp on HiDPI).
enum class Glyph { Check, Up, Down };
QString glyphUrl(Glyph g, const QColor& color) {
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    dir.mkpath(QStringLiteral("."));
    const char* name = g == Glyph::Check ? "check" : g == Glyph::Up ? "up" : "down";
    const QString path = dir.filePath(QStringLiteral("glyph-%1-%2.png").arg(QLatin1String(name), color.name().mid(1)));
    if (!QFile::exists(path)) {
        QPixmap px(48, 48);
        px.fill(Qt::transparent);
        QPainter p(&px);
        p.setRenderHint(QPainter::Antialiasing);
        QPen pen(color, g == Glyph::Check ? 5.0 : 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        QPainterPath path2;
        if (g == Glyph::Check) {
            path2.moveTo(11, 25);
            path2.lineTo(20, 34);
            path2.lineTo(37, 14);
        } else {
            const double y = g == Glyph::Up ? 31 : 17, d = g == Glyph::Up ? -11 : 11;
            path2.moveTo(12, y);
            path2.lineTo(24, y + d);
            path2.lineTo(36, y);
        }
        p.drawPath(path2);
        p.end();
        px.save(path);
    }
    return QDir::fromNativeSeparators(path);
}

QString styleSheet(const Tokens& c) {
    auto n = [](const QColor& col) { return col.name(); };
    auto rgba = [](const QColor& col) {
        return QStringLiteral("rgba(%1,%2,%3,%4)").arg(col.red()).arg(col.green()).arg(col.blue()).arg(col.alpha());
    };
    // The accent as text (selected items, links) must read on its own soft background.
    QColor accentFg = c.dark ? c.accent.lighter(135) : c.accent;
    return QStringLiteral(R"(
* { outline: 0; }
QMainWindow, QDialog { background: %1; }
QWidget#header { background: %1; }
QWidget#sidebarPane { background: %12; border-right: 1px solid %6; }
QSplitter::handle:vertical { height: 7px; background: transparent; border-top: 1px solid %6; }
QSplitter::handle:vertical:hover { background: %9; }
QSplitter::handle:horizontal { background: %6; width: 1px; }
QLabel { background: transparent; }
QLabel[heading="true"] { font-size: 20px; font-weight: 700; }
QLabel[brand="true"] { font-size: 17px; font-weight: 800; letter-spacing: 1px; }
QLabel[muted="true"] { color: %5; }
QLabel[section="true"] { color: %5; font-size: 11px; font-weight: 700; letter-spacing: 1px; padding: 12px 14px 4px 14px; }
QLabel[statValue="true"] { font-size: 15px; font-weight: 600; }
QWidget[card="true"] { background: %2; border: 1px solid %6; border-radius: 10px; }
QWidget[card="true"] QLabel { background: transparent; border: 0; }
QWidget[card="true"] QLabel[pill="true"] { border: 1px solid %6; border-radius: 9px; padding: 1px 9px; color: %5; }

QPushButton, QToolButton { background: %7; color: %4; border: 1px solid %6; border-radius: 8px; padding: 7px 16px; }
QPushButton:hover, QToolButton:hover { background: %9; }
QPushButton:pressed, QToolButton:pressed { background: %6; }
QPushButton:disabled, QToolButton:disabled { color: %5; background: %3; }
QPushButton:flat, QToolButton[flat="true"] { background: transparent; border-color: transparent; }
QPushButton:flat:hover { background: %9; }
QPushButton[primary="true"] { background: %8; color: %10; border: 1px solid %8; font-weight: 600; }
QPushButton[primary="true"]:hover { background: %8; }
QPushButton[primary="true"]:disabled { background: %3; color: %5; border-color: %6; }
QPushButton#add { padding: 10px 22px; font-size: 14px; }
QPushButton#smart { padding: 10px 18px; font-size: 13px; font-weight: 600; border-radius: 18px; }
QPushButton#smart:checked { background: %11; color: %13; border-color: %8; }
QPushButton[chip="true"] { background: transparent; border: 1px solid transparent; border-radius: 14px; padding: 5px 12px; color: %5; font-weight: 600; }
QPushButton[chip="true"]:hover { background: %9; }
QPushButton[chip="true"]:checked { background: %11; color: %13; border-color: %8; }
QToolButton#tool { padding: 6px 12px; border-color: transparent; background: transparent; }
QToolButton#tool:hover { background: %9; }
QToolButton#tool:disabled { background: transparent; }
QToolButton::menu-indicator { image: none; width: 0; }
QToolButton#footerButton { background: transparent; border: 1px solid transparent; border-radius: 8px; padding: 7px 10px; color: %5; font-weight: 600; text-align: left; }
QToolButton#footerButton:hover { background: %9; color: %4; }

QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QTimeEdit, QPlainTextEdit {
  background: %2; color: %4; border: 1px solid %6; border-radius: 8px; padding: 6px 10px;
  selection-background-color: %8; selection-color: %10; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QTimeEdit:focus { border-color: %8; }
QLineEdit#search { border-radius: 18px; padding: 8px 16px; background: %2; border-color: %6; }
QLineEdit#search:focus { border-color: %8; }
QComboBox::drop-down { border: 0; width: 22px; }
QComboBox QAbstractItemView { background: %2; border: 1px solid %6; border-radius: 8px; selection-background-color: %11; selection-color: %4; padding: 4px; }
QCheckBox { spacing: 8px; background: transparent; }

QProgressBar { background: %3; border: 0; border-radius: 6px; text-align: center; color: %4; min-height: 14px; }
QProgressBar::chunk { background: %8; border-radius: 6px; }

QTreeWidget#sidebar, QListWidget#sidebar { background: transparent; border: 0; padding: 2px 8px; }
QTreeWidget#sidebar::item { padding: 0 6px; border-radius: 8px; margin: 1px 0; }
QTreeWidget#sidebar::item:hover { background: %9; }
QTreeWidget#sidebar::item:selected { background: %11; color: %13; font-weight: 600; }
QTreeWidget#sidebar::branch, QTreeWidget#sidebar::branch:selected, QTreeWidget#sidebar::branch:hover { background: transparent; image: none; border-image: none; width: 2px; }
QListView#downloads { background: transparent; border: 0; padding: 4px 14px; }

QCheckBox::indicator, QListView::indicator, QTreeView::indicator, QTableView::indicator {
  width: 16px; height: 16px; border: 1.5px solid %5; border-radius: 5px; background: %2; }
QCheckBox::indicator:hover, QListView::indicator:hover, QTreeView::indicator:hover { border-color: %8; }
QCheckBox::indicator:checked, QListView::indicator:checked, QTreeView::indicator:checked, QTableView::indicator:checked {
  background: %8; border-color: %8; image: url("%15"); }
QCheckBox::indicator:disabled, QListView::indicator:disabled, QTreeView::indicator:disabled { border-color: %6; background: %3; }
QCheckBox:focus { color: %4; }
QSpinBox, QDoubleSpinBox, QTimeEdit { padding-right: 24px; }
QSpinBox::up-button, QDoubleSpinBox::up-button, QTimeEdit::up-button { subcontrol-origin: border; subcontrol-position: top right; width: 22px; border: 0; }
QSpinBox::down-button, QDoubleSpinBox::down-button, QTimeEdit::down-button { subcontrol-origin: border; subcontrol-position: bottom right; width: 22px; border: 0; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow, QTimeEdit::up-arrow { image: url("%16"); width: 10px; height: 10px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow, QTimeEdit::down-arrow { image: url("%17"); width: 10px; height: 10px; }
QComboBox::down-arrow { image: url("%17"); width: 10px; height: 10px; }
QLabel[tile="true"] { background: %8; border-radius: 12px; }
QLabel[subtle="true"] { color: %5; }
QTreeWidget, QTreeView { background: %2; border: 1px solid %6; border-radius: 8px; selection-background-color: %11; selection-color: %4; padding: 2px; }
QTreeWidget::item, QTreeView::item { padding: 5px 4px; border-radius: 6px; }
QPushButton:focus, QToolButton:focus { border-color: %8; }
QMessageBox { background: %1; }
QMessageBox QLabel { color: %4; }
QListWidget { background: %2; border: 1px solid %6; border-radius: 8px; padding: 4px; }
QListWidget::item { padding: 6px 8px; border-radius: 6px; }
QListWidget::item:selected { background: %11; color: %4; }
QTableWidget, QTableView { background: %2; border: 1px solid %6; border-radius: 8px; gridline-color: %6; selection-background-color: %11; selection-color: %4; }
QHeaderView::section { background: %3; color: %5; border: 0; border-bottom: 1px solid %6; padding: 6px 8px; font-weight: 600; }
QGroupBox { border: 1px solid %6; border-radius: 10px; margin-top: 14px; padding: 12px; background: %2; }
QGroupBox::title { subcontrol-origin: margin; left: 12px; padding: 0 6px; color: %5; }

QTabBar { qproperty-drawBase: 0; }
QTabWidget::pane { border: 1px solid %6; border-radius: 10px; background: %2; top: -1px; }
QTabBar::tab { background: transparent; color: %5; padding: 8px 16px; margin-right: 2px; border-radius: 8px; }
QTabBar::tab:selected { color: %4; background: %11; font-weight: 600; }
QTabBar::tab:hover:!selected { background: %9; }
QTabWidget#detailTabs::pane { border: 0; border-top: 1px solid %6; border-radius: 0; background: %1; top: 0; }
QTabWidget#detailTabs > QTabBar::tab { padding: 6px 14px; margin: 4px 2px 4px 0; }

QMenu { background: %2; border: 1px solid %6; border-radius: 10px; padding: 6px; }
QMenu::item { padding: 7px 22px; border-radius: 6px; }
QMenu::item:selected { background: %11; color: %4; }
QMenu::separator { height: 1px; background: %6; margin: 5px 8px; }
QToolTip { background: %2; color: %4; border: 1px solid %6; padding: 5px 8px; }

QStatusBar { background: %12; color: %5; border-top: 1px solid %6; }
QStatusBar::item { border: 0; }
QLabel[error="true"] { color: %14; }
QLabel[pill="true"] { border: 1px solid %6; border-radius: 9px; padding: 1px 9px; color: %5; }

QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: %6; border-radius: 4px; min-height: 36px; }
QScrollBar::handle:vertical:hover { background: %5; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: %6; border-radius: 4px; min-width: 36px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
)")
        .arg(n(c.window), n(c.base), n(c.alt), n(c.text), n(c.muted))   // %1..%5
        .arg(n(c.border), n(c.base), n(c.accent), n(c.hover), n(c.accentText))  // %6..%10 (%7: button face)
        .arg(rgba(c.accentSoft), n(c.side), n(accentFg))               // %11 soft, %12 side, %13 accent as text
        .arg(n(c.danger))                                             // %14
        .arg(glyphUrl(Glyph::Check, QColor(c.accentText)), glyphUrl(Glyph::Up, c.muted), glyphUrl(Glyph::Down, c.muted));  // %15..%17
}

bool gnomeDark(bool* known) {
    *known = false;
    QProcess p;
    p.start(QStringLiteral("gsettings"), {QStringLiteral("get"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("color-scheme")});
    if (!p.waitForFinished(1000) || p.exitCode() != 0) return false;
    QString out = QString::fromUtf8(p.readAllStandardOutput());
    *known = true;
    return out.contains(QStringLiteral("dark"));
}

bool wantDark(QApplication& app, const QString& mode, bool nativeDark) {
    if (mode == QStringLiteral("dark")) return true;
    if (mode == QStringLiteral("light")) return false;
    // On GNOME the setting is authoritative, and Qt without a GNOME platform theme reports
    // "light" (or nothing) whatever it is.
    bool known = false;
    if (qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains(QStringLiteral("GNOME"), Qt::CaseInsensitive)) {
        bool dark = gnomeDark(&known);
        if (known) return dark;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    app.styleHints()->unsetColorScheme();  // forget our own override: ask the desktop
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    auto scheme = app.styleHints()->colorScheme();
    if (scheme != Qt::ColorScheme::Unknown) return scheme == Qt::ColorScheme::Dark;
#else
    (void)app;  // Qt before 6.5 cannot say what the desktop prefers
#endif
    bool dark = gnomeDark(&known);  // Qt has no platform theme to ask here
    return known ? dark : nativeDark;
}

void apply(QApplication& app, const QString& mode, const QString& accent, bool nativeDark) {
    static bool busy = false;  // our own colour-scheme changes announce themselves
    if (busy) return;
    busy = true;
    bool dark = wantDark(app, mode, nativeDark);
    // Native dialogs (file chooser...) follow along.
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    app.styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
#endif
    g_tokens = makeTokens(dark, accent);
    const Tokens& c = g_tokens;
    QPalette p;
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.text);
    p.setColor(QPalette::Base, c.base);
    p.setColor(QPalette::AlternateBase, c.alt);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::Button, c.base);
    p.setColor(QPalette::ButtonText, c.text);
    p.setColor(QPalette::ToolTipBase, c.base);
    p.setColor(QPalette::ToolTipText, c.text);
    p.setColor(QPalette::Highlight, c.accent);
    p.setColor(QPalette::HighlightedText, c.accentText);
    p.setColor(QPalette::PlaceholderText, c.muted);
    p.setColor(QPalette::Mid, c.border);
    p.setColor(QPalette::Link, c.accent);
    p.setColor(QPalette::Disabled, QPalette::Text, c.muted);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, c.muted);
    p.setColor(QPalette::Disabled, QPalette::WindowText, c.muted);
    app.setPalette(p);
    app.setStyleSheet(styleSheet(c));
    busy = false;
}

}  // namespace

const Tokens& tokens() { return g_tokens; }

QColor withAlpha(QColor c, double alpha) {
    c.setAlphaF(alpha);
    return c;
}

namespace {
QString g_accent = QStringLiteral("blue");
}  // namespace

void applyTheme(QApplication& app, const QString& mode, const QString& accent) {
    static bool first = true;
    static bool nativeDark = false;
    static QProcess* monitor = nullptr;
    static QString current;
    if (first) {  // what the desktop gave us, before we paint over it
        first = false;
        nativeDark = app.palette().color(QPalette::Window).lightness() < 128;
        app.setStyle(QStringLiteral("Fusion"));
        QFont f = app.font();
        if (f.pointSizeF() > 0) f.setPointSizeF(std::max(10.0, f.pointSizeF()));
        app.setFont(f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        QObject::connect(app.styleHints(), &QStyleHints::colorSchemeChanged, &app, [&app] {
            if (current == QStringLiteral("system")) apply(app, current, g_accent, nativeDark);
        });
#endif
        // GNOME announces the switch through gsettings, not through Qt.
        monitor = new QProcess(&app);
        QObject::connect(monitor, &QProcess::readyRead, &app, [&app] {
            monitor->readAll();
            if (current == QStringLiteral("system")) apply(app, current, g_accent, nativeDark);
        });
        monitor->start(QStringLiteral("gsettings"), {QStringLiteral("monitor"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("color-scheme")});
    }
    current = mode;
    g_accent = accent;
    apply(app, mode, accent, nativeDark);
}

}  // namespace fdl

#include "fdl/gui/ui/Theme.hpp"

#include <QApplication>
#include <QFont>
#include <QGuiApplication>
#include <QPalette>
#include <QProcess>
#include <QStyleHints>

namespace fdl {

namespace {

struct Colors {
    QColor window, base, alt, side, text, muted, border, button, accent, accentText, hover, danger;
};

Colors colors(bool dark) {
    Colors c;
    c.accent = QColor(dark ? "#4c8dff" : "#2f6fed");
    c.accentText = QColor("#ffffff");
    c.danger = QColor(dark ? "#ff6b6b" : "#d93a3a");
    if (dark) {
        c.window = "#101216";
        c.base = "#1e222a";
        c.alt = "#2a2f39";
        c.side = "#171a20";
        c.text = "#e8eaee";
        c.muted = "#98a1b0";
        c.border = "#3a414e";
        c.button = "#2a2f39";
        c.hover = "#353b48";
    } else {
        c.window = "#e4e7ed";
        c.base = "#ffffff";
        c.alt = "#eceff4";
        c.side = "#d9dde6";
        c.text = "#1b1e24";
        c.muted = "#616978";
        c.border = "#c3c9d6";
        c.button = "#ffffff";
        c.hover = "#dde2ec";
    }
    return c;
}

QString styleSheet(const Colors& c) {
    auto n = [](const QColor& col) { return col.name(); };
    QColor soft = c.accent;
    soft.setAlpha(46);
    QString selected = QStringLiteral("rgba(%1,%2,%3,%4)").arg(soft.red()).arg(soft.green()).arg(soft.blue()).arg(soft.alpha());
    return QStringLiteral(R"(
* { outline: 0; }
QMainWindow, QDialog { background: %1; }
QWidget#header { background: %2; border-bottom: 1px solid %6; }
QSplitter::handle { background: %6; width: 1px; }
QLabel { background: transparent; }
QLabel[heading="true"] { font-size: 19px; font-weight: 700; }
QLabel[muted="true"] { color: %5; }
QLabel[statValue="true"] { font-size: 15px; font-weight: 600; }
QWidget[card="true"] { background: %2; border: 1px solid %6; border-radius: 10px; }
QWidget[card="true"] QLabel { background: transparent; border: 0; }

QPushButton, QToolButton { background: %7; color: %4; border: 1px solid %6; border-radius: 8px; padding: 7px 16px; }
QPushButton:hover, QToolButton:hover { background: %9; }
QPushButton:pressed, QToolButton:pressed { background: %6; }
QPushButton:disabled, QToolButton:disabled { color: %5; background: %3; }
QPushButton:flat, QToolButton[flat="true"] { background: transparent; border-color: transparent; }
QPushButton:flat:hover { background: %9; }
QPushButton[primary="true"] { background: %8; color: %10; border: 1px solid %8; font-weight: 600; }
QPushButton[primary="true"]:hover { background: %8; }
QPushButton[primary="true"]:disabled { background: %3; color: %5; border-color: %6; }
QPushButton#add { padding: 11px 24px; font-size: 14px; }
QPushButton#smart { padding: 11px 20px; font-size: 14px; font-weight: 600; }
QPushButton#smart:checked { background: %8; color: %10; border-color: %8; }
QToolButton#tool { padding: 6px 12px; border-color: transparent; background: transparent; }
QToolButton#tool:hover { background: %9; }
QToolButton#tool:disabled { background: transparent; }
QToolButton::menu-indicator { image: none; width: 0; }

QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QTimeEdit, QPlainTextEdit {
  background: %2; color: %4; border: 1px solid %6; border-radius: 8px; padding: 6px 10px;
  selection-background-color: %8; selection-color: %10; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QTimeEdit:focus { border-color: %8; }
QLineEdit#search { border-radius: 18px; padding: 7px 14px; background: %3; border-color: transparent; }
QLineEdit#search:focus { border-color: %8; background: %2; }
QComboBox::drop-down { border: 0; width: 22px; }
QComboBox QAbstractItemView { background: %2; border: 1px solid %6; border-radius: 8px; selection-background-color: %11; selection-color: %4; padding: 4px; }
QCheckBox { spacing: 8px; background: transparent; }

QProgressBar { background: %3; border: 0; border-radius: 6px; text-align: center; color: %4; min-height: 14px; }
QProgressBar::chunk { background: %8; border-radius: 6px; }

QTreeWidget#sidebar, QListWidget#sidebar { background: %12; border: 0; border-right: 1px solid %6; padding: 10px 6px; }
QTreeWidget#sidebar::item { padding: 8px 10px; border-radius: 8px; margin: 1px 4px; }
QTreeWidget#sidebar::item:hover { background: %9; }
QTreeWidget#sidebar::item:selected { background: %8; color: %10; font-weight: 600; }
QTreeWidget#sidebar::branch, QTreeWidget#sidebar::branch:selected, QTreeWidget#sidebar::branch:hover { background: transparent; image: none; border-image: none; width: 2px; }
QListView#downloads { background: transparent; border: 0; padding: 6px 10px; }

QListWidget { background: %2; border: 1px solid %6; border-radius: 8px; padding: 4px; }
QListWidget::item { padding: 4px 6px; border-radius: 6px; }
QListWidget::item:selected { background: %11; color: %4; }
QTableWidget, QTableView { background: %2; border: 1px solid %6; border-radius: 8px; gridline-color: %6; selection-background-color: %11; selection-color: %4; }
QHeaderView::section { background: %3; color: %5; border: 0; border-bottom: 1px solid %6; padding: 6px 8px; font-weight: 600; }
QGroupBox { border: 1px solid %6; border-radius: 10px; margin-top: 14px; padding: 12px; background: %2; }
QGroupBox::title { subcontrol-origin: margin; left: 12px; padding: 0 6px; color: %5; }

QTabWidget::pane { border: 1px solid %6; border-radius: 10px; background: %2; top: -1px; }
QTabBar::tab { background: transparent; color: %5; padding: 8px 16px; margin-right: 2px; border-radius: 8px; }
QTabBar::tab:selected { color: %4; background: %11; font-weight: 600; }
QTabBar::tab:hover:!selected { background: %9; }

QMenu { background: %2; border: 1px solid %6; border-radius: 10px; padding: 6px; }
QMenu::item { padding: 7px 22px; border-radius: 6px; }
QMenu::item:selected { background: %11; color: %4; }
QMenu::separator { height: 1px; background: %6; margin: 5px 8px; }
QToolTip { background: %2; color: %4; border: 1px solid %6; padding: 5px 8px; }

QStatusBar { background: %2; color: %5; border-top: 1px solid %6; }
QStatusBar::item { border: 0; }

QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: %6; border-radius: 4px; min-height: 36px; }
QScrollBar::handle:vertical:hover { background: %5; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: %6; border-radius: 4px; min-width: 36px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
)")
        .arg(n(c.window), n(c.base), n(c.alt), n(c.text), n(c.muted))   // %1..%5
        .arg(n(c.border), n(c.button), n(c.accent), n(c.hover), n(c.accentText))  // %6..%10
        .arg(selected, n(c.side));                                       // %11, %12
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
    app.styleHints()->unsetColorScheme();  // forget our own override: ask the desktop
    auto scheme = app.styleHints()->colorScheme();
    if (scheme != Qt::ColorScheme::Unknown) return scheme == Qt::ColorScheme::Dark;
    bool dark = gnomeDark(&known);  // Qt has no platform theme to ask here
    return known ? dark : nativeDark;
}

void apply(QApplication& app, const QString& mode, bool nativeDark) {
    static bool busy = false;  // our own colour-scheme changes announce themselves
    if (busy) return;
    busy = true;
    bool dark = wantDark(app, mode, nativeDark);
    // Native dialogs (file chooser...) follow along.
    app.styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    Colors c = colors(dark);
    QPalette p;
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.text);
    p.setColor(QPalette::Base, c.base);
    p.setColor(QPalette::AlternateBase, c.alt);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::Button, c.button);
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

void applyTheme(QApplication& app, const QString& mode) {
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
        QObject::connect(app.styleHints(), &QStyleHints::colorSchemeChanged, &app, [&app] {
            if (current == QStringLiteral("system")) apply(app, current, nativeDark);
        });
        // GNOME announces the switch through gsettings, not through Qt.
        monitor = new QProcess(&app);
        QObject::connect(monitor, &QProcess::readyRead, &app, [&app] {
            monitor->readAll();
            if (current == QStringLiteral("system")) apply(app, current, nativeDark);
        });
        monitor->start(QStringLiteral("gsettings"), {QStringLiteral("monitor"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("color-scheme")});
    }
    current = mode;
    apply(app, mode, nativeDark);
}

}  // namespace fdl

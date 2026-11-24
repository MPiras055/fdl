#pragma once
// One set of line icons for the whole window, drawn with QPainter on a 24x24 grid (no image
// files, no emoji: they look the same on every system and take the theme's colours).
#include <QColor>
#include <QIcon>
#include <QString>
#include <QWidget>

class QPainter;

namespace fdl {

enum class Icon {
    Play, Pause, StopAll, Trash, Folder, Settings, Search, Plus, Bolt, Download, Check, Alert, Clock,
    Grid, Film, Music, FileText, Archive, Box, Image, Moon, Sun, Close, Link, ChevronUp, ChevronDown
};

// Draws `icon` into `r` (any size) with the given colour.
void drawIcon(QPainter* p, const QRectF& r, Icon icon, const QColor& color, double stroke = 1.75);

// A QIcon that paints itself with the current theme at draw time: normal, hovered, selected
// and disabled states each get their colour, and it follows theme and accent changes.
// `onAccent`: for a button filled with the accent colour (the icon takes the text colour on it).
QIcon icon(Icon i, bool onAccent = false);

// The icon for a category by its name ("Video" -> Film, ...).
Icon categoryIcon(const QString& name);

// The logo: a rounded accent tile with a download arrow.
class BrandMark : public QWidget {
    Q_OBJECT
public:
    explicit BrandMark(int size = 28, QWidget* parent = nullptr) : QWidget(parent) { setFixedSize(size, size); }

protected:
    void paintEvent(QPaintEvent*) override;
};

}  // namespace fdl

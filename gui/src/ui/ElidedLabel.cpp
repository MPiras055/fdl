#include "fdl/gui/ui/ElidedLabel.hpp"

#include <QAction>
#include <QClipboard>
#include <QGuiApplication>
#include <QPainter>

#include <algorithm>

namespace fdl {

ElidedLabel::ElidedLabel(Qt::TextElideMode mode, QWidget* parent) : QLabel(parent), mode_(mode) {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);  // (minimumSizeHint is 0: it can still shrink)
    setContextMenuPolicy(Qt::ActionsContextMenu);
    auto* copy = new QAction(tr("Copy"), this);
    connect(copy, &QAction::triggered, this, [this] { QGuiApplication::clipboard()->setText(full_); });
    addAction(copy);
}

void ElidedLabel::setText(const QString& text) {
    if (text == full_) return;
    full_ = text;
    QLabel::setText(QString());  // nothing for QLabel to measure
    updateGeometry();
    update();
}

QSize ElidedLabel::sizeHint() const {
    const QFontMetrics fm(font());
    return {std::min(fm.horizontalAdvance(full_) + 2, 420), fm.height() + 2};
}

QSize ElidedLabel::minimumSizeHint() const { return {0, QFontMetrics(font()).height() + 2}; }

void ElidedLabel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setPen(palette().color(QPalette::WindowText));
    const QFontMetrics fm(font());
    const QString shown = fm.elidedText(full_, mode_, width());
    p.drawText(rect(), int(alignment()) | Qt::AlignVCenter, shown);
    setToolTip(shown == full_ ? QString() : full_);
}

}  // namespace fdl

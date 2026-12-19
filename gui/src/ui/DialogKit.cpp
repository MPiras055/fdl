#include "fdl/gui/ui/DialogKit.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

namespace fdl {

QVBoxLayout* dialogLayout(QDialog* dlg) {
    auto* lay = new QVBoxLayout(dlg);
    lay->setContentsMargins(20, 18, 20, 16);
    lay->setSpacing(14);
    return lay;
}

QWidget* dialogHeader(Icon ic, const QString& title, const QString& subtitle) {
    auto* w = new QWidget;
    auto* row = new QHBoxLayout(w);
    row->setContentsMargins(0, 0, 0, 2);
    row->setSpacing(14);

    auto* tile = new QLabel;
    tile->setFixedSize(44, 44);
    tile->setAlignment(Qt::AlignCenter);
    tile->setProperty("tile", true);
    tile->setPixmap(icon(ic, true).pixmap(22, 22));
    row->addWidget(tile, 0, Qt::AlignTop);

    auto* text = new QVBoxLayout;
    text->setSpacing(2);
    auto* t = new QLabel(title);
    t->setProperty("heading", true);
    text->addWidget(t);
    if (!subtitle.isEmpty()) {
        auto* s = new QLabel(subtitle);
        s->setProperty("subtle", true);
        s->setWordWrap(true);
        text->addWidget(s);
    }
    row->addLayout(text, 1);
    return w;
}

void stylePrimary(QDialogButtonBox* box, QPushButton* primary) {
    for (auto* b : box->buttons()) {
        b->setProperty("primary", b == primary);
        if (auto* pb = qobject_cast<QPushButton*>(b)) {
            pb->setAutoDefault(pb == primary);
            pb->setDefault(pb == primary);
        }
        b->setMinimumWidth(96);
        b->style()->unpolish(b);
        b->style()->polish(b);
    }
}

}  // namespace fdl

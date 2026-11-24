#pragma once
// A label for text we don't control (addresses, paths, error messages): it never asks for
// more width than it is given - long text is shortened with an ellipsis, the whole text is
// in the tooltip and "Copy" in the context menu. A plain QLabel wants room for its whole
// text (word-wrapped ones too, when a word like a signed URL can't be broken), which
// stretched the window across the screen.
#include <QLabel>

namespace fdl {

class ElidedLabel : public QLabel {
    Q_OBJECT
public:
    explicit ElidedLabel(Qt::TextElideMode mode = Qt::ElideMiddle, QWidget* parent = nullptr);
    // Not virtual: use through an ElidedLabel pointer.
    void setText(const QString& text);
    QString fullText() const { return full_; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QString full_;
    Qt::TextElideMode mode_;
};

}  // namespace fdl

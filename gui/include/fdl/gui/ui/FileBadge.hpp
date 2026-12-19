#pragma once
// The file's kind as a small coloured tile ("MKV" in violet, "ISO" in amber, ...): in the
// list, in the dialogs, one look everywhere.
#include <QColor>
#include <QString>
#include <QWidget>

class QPainter;

namespace fdl {

struct FileKind {
    QString label;  // the extension, upper case, at most 4 letters ("FILE" when there is none)
    QColor color;
};

FileKind fileKind(const QString& fileName);

// Draws the tile into `r`. `strong`: a more opaque background (finished or running items).
void drawFileBadge(QPainter* p, const QRectF& r, const QString& fileName, bool strong = true);

class FileBadge : public QWidget {
    Q_OBJECT
public:
    explicit FileBadge(int size = 52, QWidget* parent = nullptr) : QWidget(parent) { setFixedSize(size, size); }
    void setFileName(const QString& name) {
        name_ = name;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QString name_;
};

}  // namespace fdl

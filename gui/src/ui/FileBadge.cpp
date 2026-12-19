#include "fdl/gui/ui/FileBadge.hpp"

#include <QFileInfo>
#include <QPainter>

namespace fdl {

FileKind fileKind(const QString& name) {
    QString ext = QFileInfo(name).suffix().toLower();
    auto in = [&](std::initializer_list<const char*> l) {
        for (auto* e : l)
            if (ext == QLatin1String(e)) return true;
        return false;
    };
    QColor c;
    if (in({"mp4", "mkv", "webm", "avi", "mov", "m4v", "flv", "wmv", "ts", "mpg", "mpeg"})) c = QColor("#8b5cf6");
    else if (in({"mp3", "m4a", "flac", "ogg", "opus", "wav", "aac", "wma"})) c = QColor("#ec4899");
    else if (in({"zip", "rar", "7z", "tar", "gz", "xz", "bz2", "zst", "iso", "tgz"})) c = QColor("#f59e0b");
    else if (in({"pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "odt", "ods", "txt", "epub"})) c = QColor("#3b82f6");
    else if (in({"exe", "msi", "dmg", "pkg", "deb", "rpm", "appimage", "apk", "sh", "flatpakref"})) c = QColor("#10b981");
    else c = QColor("#64748b");
    return {ext.isEmpty() ? QStringLiteral("FILE") : ext.left(4).toUpper(), c};
}

void drawFileBadge(QPainter* p, const QRectF& r, const QString& fileName, bool strong) {
    const FileKind kind = fileKind(fileName);
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    QColor soft = kind.color;
    soft.setAlpha(strong ? 60 : 36);
    p->setPen(Qt::NoPen);
    p->setBrush(soft);
    p->drawRoundedRect(r, r.width() * 0.24, r.width() * 0.24);
    p->setPen(kind.color);
    QFont f = p->font();
    f.setBold(true);
    f.setPixelSize(int(r.height() * (kind.label.size() > 3 ? 0.27 : 0.32)));
    p->setFont(f);
    p->drawText(r, Qt::AlignCenter, kind.label);
    p->restore();
}

void FileBadge::paintEvent(QPaintEvent*) {
    QPainter p(this);
    drawFileBadge(&p, QRectF(rect()), name_);
}

}  // namespace fdl

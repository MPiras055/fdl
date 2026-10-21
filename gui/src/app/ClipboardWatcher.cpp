#include "fdl/gui/app/ClipboardWatcher.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QUrl>

namespace fdl {

ClipboardWatcher::ClipboardWatcher(QObject* parent) : QObject(parent) {
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &ClipboardWatcher::check);
    last_ = QGuiApplication::clipboard()->text().trimmed();  // ignore what was there at startup
}

void ClipboardWatcher::check() {
    QString text = QGuiApplication::clipboard()->text().trimmed();
    if (text == last_) return;
    last_ = text;
    if (!enabled_ || text.size() > 4096 || text.contains(QRegularExpression(QStringLiteral("\\s")))) return;
    QUrl url(text, QUrl::StrictMode);
    static const QStringList schemes{QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("ftp")};
    if (!url.isValid() || !schemes.contains(url.scheme())) return;
    QString file = url.fileName().toLower();
    auto dot = file.lastIndexOf('.');
    if (dot < 0 || !ext_.contains(file.mid(dot + 1))) return;
    emit urlCopied(text);
}

}  // namespace fdl

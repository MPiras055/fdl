#pragma once
#include <QObject>
#include <QStringList>

namespace fdl {

// Emits urlCopied() when the clipboard starts holding a single URL whose path ends in
// one of the watched extensions.
class ClipboardWatcher : public QObject {
    Q_OBJECT
public:
    explicit ClipboardWatcher(QObject* parent = nullptr);
    void setEnabled(bool on) { enabled_ = on; }
    void setExtensions(const QStringList& ext) { ext_ = ext; }

signals:
    void urlCopied(const QString& url);

private:
    void check();
    bool enabled_ = true;
    QStringList ext_;
    QString last_;
};

}  // namespace fdl

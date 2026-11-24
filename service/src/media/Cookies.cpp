#include "fdl/service/media/Cookies.hpp"

#include <QDir>

#include "fdl/media/Cookies.hpp"

namespace fdl {

std::unique_ptr<QTemporaryFile> writeCookieFile(const std::string& cookiesJson) {
    std::string text = netscapeCookies(cookiesJson);
    if (text.empty()) return nullptr;
    auto file = std::make_unique<QTemporaryFile>(QDir::tempPath() + QStringLiteral("/fdl-cookies-XXXXXX.txt"));
    if (!file->open()) return nullptr;  // created 0600
    file->write(text.data(), static_cast<qint64>(text.size()));
    file->flush();
    return file;
}

void removeStaleCookieFiles() {
    QDir tmp(QDir::tempPath());
    for (const auto& f : tmp.entryInfoList({QStringLiteral("fdl-cookies-*.txt")}, QDir::Files))
        if (f.isWritable()) QFile::remove(f.absoluteFilePath());
}

}  // namespace fdl

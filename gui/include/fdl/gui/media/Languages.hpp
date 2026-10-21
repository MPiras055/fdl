#pragma once
// Language codes from yt-dlp ("ita", "en-US", "ita-forced") for display and defaults.
#include <QLocale>
#include <QString>

#include <string>
#include <vector>

#include "fdl/media/Media.hpp"

namespace fdl {

inline QLocale::Language languageOf(const std::string& code) {
    return QLocale::codeToLanguage(QString::fromStdString(code).section(u'-', 0, 0));
}

// "Italian", "English (forced)"; the raw code if Qt doesn't know it.
inline QString languageName(const std::string& code, const std::string& note = {}) {
    QLocale::Language l = languageOf(code);
    if (l == QLocale::AnyLanguage || l == QLocale::C)
        return QString::fromStdString(!note.empty() ? note : code.empty() ? std::string("Default") : code);
    QString name = QLocale::languageToString(l);
    QString rest = QString::fromStdString(code).section(u'-', 1);
    return rest.isEmpty() ? name : QStringLiteral("%1 (%2)").arg(name, rest);
}

// Same track for remembering choices across videos: "ita" ~ "it", "en-US" ~ "eng-US".
inline bool sameLanguageTrack(const std::string& a, const std::string& b) {
    if (a == b) return true;
    QLocale::Language la = languageOf(a);
    return la != QLocale::AnyLanguage && la == languageOf(b) &&
           QString::fromStdString(a).section(u'-', 1) == QString::fromStdString(b).section(u'-', 1);
}

// The audio track in the system language, else "" (= the best one).
inline std::string preferredAudioLanguage(const std::vector<AudioTrack>& tracks) {
    QLocale::Language sys = QLocale::system().language();
    for (const auto& t : tracks)
        if (!t.language.empty() && languageOf(t.language) == sys) return t.language;
    return {};
}

}  // namespace fdl

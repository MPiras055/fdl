#include "fdl/model/Settings.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

namespace fdl {

// defaultDownloadDir() / configDir(): platform/<os>/Paths.cpp.

Settings Settings::defaults() {
    Settings s;
    s.downloadDir = defaultDownloadDir().string();
    s.categories = {
        {"Compressed", {"zip", "rar", "7z", "tar", "gz", "bz2", "xz", "zst", "tgz", "iso"}, "Compressed"},
        {"Documents", {"pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "odt", "ods", "txt", "epub"}, "Documents"},
        {"Music", {"mp3", "flac", "ogg", "opus", "wav", "m4a", "aac", "wma"}, "Music"},
        {"Video", {"mp4", "mkv", "webm", "avi", "mov", "wmv", "flv", "m4v", "mpg", "mpeg", "ts"}, "Video"},
        {"Programs", {"exe", "msi", "dmg", "pkg", "deb", "rpm", "appimage", "apk", "flatpakref", "sh"}, "Programs"},
    };
    for (const auto& c : s.categories)
        s.clipboardExtensions.insert(s.clipboardExtensions.end(), c.extensions.begin(), c.extensions.end());
    return s;
}

const Category* Settings::categoryFor(const std::string& fileName) const {
    auto ext = fs::path(fileName).extension().string();
    if (ext.size() < 2) return nullptr;
    ext.erase(0, 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    for (const auto& c : categories)
        if (std::find(c.extensions.begin(), c.extensions.end(), ext) != c.extensions.end()) return &c;
    return nullptr;
}

fs::path Settings::dirFor(const std::string& fileName) const {
    fs::path base = downloadDir.empty() ? defaultDownloadDir() : fs::path(downloadDir);
    if (!useCategories) return base;
    const Category* c = categoryFor(fileName);
    if (!c || c->folder.empty()) return base;
    fs::path f(c->folder);
    return f.is_absolute() ? f : base / f;
}

void to_json(nlohmann::json& j, const Settings& s) {
    auto cats = nlohmann::json::array();
    for (const auto& c : s.categories) cats.push_back({{"name", c.name}, {"extensions", c.extensions}, {"folder", c.folder}});
    j = nlohmann::json{
        {"downloadDir", s.downloadDir},
        {"connections", s.connections},
        {"adaptiveConnections", s.adaptiveConnections},
        {"autoExtract", s.autoExtract},
        {"deleteArchiveAfterExtract", s.deleteArchiveAfterExtract},
        {"extractThreads", s.extractThreads},
        {"maxConcurrent", s.maxConcurrent},
        {"idleQuitMinutes", s.idleQuitMinutes},
        {"speedLimit", s.speedLimit},
        {"proxy", s.proxy},
        {"userAgent", s.userAgent},
        {"useCategories", s.useCategories},
        {"smartDownloads", s.smartDownloads},
        {"theme", s.theme},
        {"accent", s.accent},
        {"checkForUpdates", s.checkForUpdates},
        {"monitorClipboard", s.monitorClipboard},
        {"clipboardExtensions", s.clipboardExtensions},
        {"schedule", {{"enabled", s.schedule.enabled}, {"start", s.schedule.startMinute}, {"stop", s.schedule.stopMinute}}},
        {"categories", cats},
        {"subtitleLanguages", s.subtitleLanguages},
        {"subtitleFormat", s.subtitleFormat},
    };
}

void from_json(const nlohmann::json& j, Settings& s) {
    Settings d = Settings::defaults();
    s.downloadDir = j.value("downloadDir", d.downloadDir);
    s.connections = std::clamp(j.value("connections", d.connections), 1, 32);
    s.adaptiveConnections = j.value("adaptiveConnections", d.adaptiveConnections);
    s.autoExtract = j.value("autoExtract", d.autoExtract);
    s.deleteArchiveAfterExtract = j.value("deleteArchiveAfterExtract", d.deleteArchiveAfterExtract);
    s.extractThreads = std::clamp(j.value("extractThreads", d.extractThreads), 0, 64);
    s.maxConcurrent = std::clamp(j.value("maxConcurrent", d.maxConcurrent), 1, 64);
    s.idleQuitMinutes = std::clamp(j.value("idleQuitMinutes", d.idleQuitMinutes), 0, 1440);
    s.speedLimit = std::max<std::int64_t>(0, j.value("speedLimit", d.speedLimit));
    s.subtitleLanguages = j.value("subtitleLanguages", d.subtitleLanguages);
    s.subtitleFormat = j.value("subtitleFormat", d.subtitleFormat) == "srt" ? "srt" : "vtt";
    s.proxy = j.value("proxy", d.proxy);
    s.userAgent = j.value("userAgent", d.userAgent);
    s.useCategories = j.value("useCategories", d.useCategories);
    s.smartDownloads = j.value("smartDownloads", d.smartDownloads);
    s.theme = j.value("theme", d.theme);
    if (s.theme != "light" && s.theme != "dark") s.theme = "system";
    s.accent = j.value("accent", d.accent);
    if (const char* known[] = {"blue", "violet", "cyan", "emerald", "amber", "rose", "graphite"};
        std::none_of(std::begin(known), std::end(known), [&](const char* k) { return s.accent == k; }))
        s.accent = "blue";
    s.checkForUpdates = j.value("checkForUpdates", d.checkForUpdates);
    s.monitorClipboard = j.value("monitorClipboard", d.monitorClipboard);
    s.clipboardExtensions = j.value("clipboardExtensions", d.clipboardExtensions);
    s.schedule = d.schedule;
    if (auto it = j.find("schedule"); it != j.end() && it->is_object()) {
        s.schedule.enabled = it->value("enabled", false);
        s.schedule.startMinute = std::clamp(it->value("start", d.schedule.startMinute), 0, 1439);
        s.schedule.stopMinute = std::clamp(it->value("stop", d.schedule.stopMinute), 0, 1439);
    }
    s.categories = d.categories;
    if (auto it = j.find("categories"); it != j.end() && it->is_array()) {
        s.categories.clear();
        for (const auto& c : *it)
            s.categories.push_back({c.value("name", std::string{}), c.value("extensions", std::vector<std::string>{}),
                                    c.value("folder", std::string{})});
    }
}

}  // namespace fdl

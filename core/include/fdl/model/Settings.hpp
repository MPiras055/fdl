#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "fdl/model/Schedule.hpp"

namespace fdl {

struct Category {
    std::string name;
    std::vector<std::string> extensions;  // lower-case, without dot
    std::string folder;                   // absolute, or relative to Settings::downloadDir
};

struct Settings {
    std::string downloadDir;             // default: ~/Downloads
    int connections = 16;                // max per download, 1..32 (adaptive: starts at 8)
    bool adaptiveConnections = true;     // start with 8 and grow CUBIC-style while speed improves
    bool autoExtract = true;             // unpack archives after download
    bool deleteArchiveAfterExtract = false;
    int extractThreads = 0;              // 0 = number of CPU cores
    int maxConcurrent = 3;               // simultaneously active downloads (the queue: the rest wait)
    int idleQuitMinutes = 10;            // the engine exits after this long with nothing to do (0 = stay); paused work is kept
    std::int64_t speedLimit = 0;         // bytes/s, 0 = unlimited (global)
    std::string proxy;                   // e.g. "http://host:3128", "socks5h://host:1080"
    std::string userAgent = "fdl/0.1";
    bool useCategories = true;
    bool smartDownloads = true;          // downloads sent from the browser start at once (earlier choices, else defaults)
    std::string theme = "system";        // "system" | "light" | "dark"
    std::string accent = "blue";         // "blue" | "violet" | "cyan" | "emerald" | "amber" | "rose" | "graphite"
    bool checkForUpdates = true;         // look for a newer release now and then (one request a day to GitHub)
    bool monitorClipboard = true;
    std::vector<std::string> clipboardExtensions;
    Schedule schedule;
    std::vector<Category> categories;
    // Media downloads: subtitles picked last time (preselected next time) and their format.
    std::vector<std::string> subtitleLanguages;
    std::string subtitleFormat = "vtt";  // "vtt" (as served) or "srt" (converted)

    static Settings defaults();

    // Category whose extension list contains `fileName`'s extension, or nullptr.
    const Category* categoryFor(const std::string& fileName) const;
    // Directory to save `fileName` into (category folder if enabled, else downloadDir).
    std::filesystem::path dirFor(const std::string& fileName) const;
};

void to_json(nlohmann::json& j, const Settings& s);
void from_json(const nlohmann::json& j, Settings& s);

std::filesystem::path defaultDownloadDir();
std::filesystem::path configDir();  // ~/.config/fdl, %APPDATA%\fdl, ~/Library/Application Support/fdl

}  // namespace fdl

#pragma once
// Where a download's files go: the folder, a free name, and the companion files.
#include <filesystem>
#include <string>

#include "fdl/model/Download.hpp"
#include "fdl/model/Settings.hpp"

namespace fdl {

struct DownloadPaths {
    std::filesystem::path final;    // the finished file
    std::filesystem::path part;     // <final>.part while downloading
    std::filesystem::path sidecar;  // <final>.fdl.json: resume data
};

DownloadPaths pathsFor(const std::filesystem::path& final);

// The request's folder, else the settings' (category) folder for `name`; created if missing.
std::filesystem::path downloadFolder(const DownloadRequest& req, const Settings& settings, const std::string& name);

// `want` if neither it nor its .part/.fdl.json exist, else "name (1).ext", "name (2).ext", ...
std::filesystem::path pickFreePath(const std::filesystem::path& want);

}  // namespace fdl

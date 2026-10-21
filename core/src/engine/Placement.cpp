#include "fdl/engine/Placement.hpp"

#include <format>

namespace fs = std::filesystem;

namespace fdl {

DownloadPaths pathsFor(const fs::path& final) {
    DownloadPaths p{final, final, final};
    p.part += ".part";
    p.sidecar += ".fdl.json";
    return p;
}

fs::path downloadFolder(const DownloadRequest& req, const Settings& settings, const std::string& name) {
    fs::path dir = req.dir.empty() ? settings.dirFor(name) : fs::path(req.dir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

fs::path pickFreePath(const fs::path& want) {
    std::error_code ec;
    auto taken = [&](const fs::path& p) {
        auto paths = pathsFor(p);
        return fs::exists(paths.final, ec) || fs::exists(paths.part, ec) || fs::exists(paths.sidecar, ec);
    };
    if (!taken(want)) return want;
    auto stem = want.stem().string(), ext = want.extension().string();
    for (int i = 1;; ++i) {
        auto cand = want.parent_path() / std::format("{} ({}){}", stem, i, ext);
        if (!taken(cand)) return cand;
    }
}

}  // namespace fdl

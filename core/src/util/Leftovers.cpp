#include "fdl/util/Leftovers.hpp"

#include <algorithm>
#include <set>

namespace fs = std::filesystem;

namespace fdl {

namespace {

const char* kindOf(const std::string& name, bool dir) {
    if (dir) return name.ends_with(".fdlfrags") ? "HLS fragments" : nullptr;
    if (name.find(".part-Frag") != std::string::npos) return "yt-dlp fragment";
    if (name.ends_with(".ytdl")) return "yt-dlp state";
    if (name.ends_with(".part")) return "partial download";
    if (name.ends_with(".fdl.json") || name.ends_with(".fdl.json.tmp")) return "resume data";
    if (name.find(".fdltmp.") != std::string::npos) return "unfinished merge";
    return nullptr;
}

std::int64_t sizeOf(const fs::directory_entry& e) {
    std::error_code ec;
    if (!e.is_directory(ec)) return static_cast<std::int64_t>(e.file_size(ec));
    std::int64_t n = 0;
    for (const auto& f : fs::recursive_directory_iterator(e.path(), ec))
        if (f.is_regular_file(ec)) n += static_cast<std::int64_t>(f.file_size(ec));
    return n;
}

}  // namespace

std::vector<Leftover> findLeftovers(const std::vector<fs::path>& dirs, const std::vector<std::string>& keepStems) {
    std::vector<Leftover> out;
    std::set<fs::path> seen;
    for (const auto& d : dirs) {
        std::error_code ec;
        auto dir = fs::weakly_canonical(d, ec);
        if (ec || !seen.insert(dir).second) continue;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            auto name = e.path().filename().string();
            const char* kind = kindOf(name, e.is_directory(ec));
            if (!kind) continue;
            bool kept = std::any_of(keepStems.begin(), keepStems.end(), [&](const std::string& stem) {
                return !stem.empty() && name.size() > stem.size() && name.starts_with(stem) && name[stem.size()] == '.';
            });
            if (!kept) out.push_back({e.path(), sizeOf(e), kind});
        }
    }
    std::sort(out.begin(), out.end(), [](const Leftover& a, const Leftover& b) { return a.path < b.path; });
    return out;
}

}  // namespace fdl

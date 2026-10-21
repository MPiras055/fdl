#pragma once
// Debris of interrupted downloads that no download in the list will pick up again.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace fdl {

struct Leftover {
    std::filesystem::path path;
    std::int64_t size = 0;  // bytes (folders: their contents)
    std::string kind;       // e.g. "partial download", "HLS fragments", "yt-dlp fragment"
};

// Looks in `dirs` (not recursively) for fdl's .part / .fdl.json / .fdlfrags / merge temp
// files and yt-dlp's .part / .part-FragN / .ytdl files. Anything whose name starts with one
// of `keepStems` followed by '.' belongs to a download still in the list and is skipped
// ("video" keeps "video.mp4.part", "video.f137.mp4.part", ...).
std::vector<Leftover> findLeftovers(const std::vector<std::filesystem::path>& dirs,
                                    const std::vector<std::string>& keepStems);

}  // namespace fdl

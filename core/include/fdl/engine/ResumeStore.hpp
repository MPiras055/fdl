#pragma once
// Resume data ("sidecar", <final>.fdl.json): what each transfer needs to continue after a
// pause, crash or restart. The engine adds the common fields (version, url, key); each
// transfer stores its own (segment table / appended HLS entries) and validates them.
#include <filesystem>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "fdl/io/LaneWriter.hpp"
#include "fdl/model/Download.hpp"

namespace fdl {

// What identifies "the same download": the request's resume key, else its URL.
std::string resumeKey(const DownloadRequest& req);

// Media keys ("media:<extractor>:<id>:<format>") are compared without URL queries: older
// ones carried the site's access token in the id. Plain URL keys must match exactly
// ("get?id=1" isn't "get?id=2").
bool sameResumeKey(const std::string& a, const std::string& b);

// The sidecar if it and the .part file exist and it belongs to `req`.
std::optional<nlohmann::json> loadResumeData(const std::filesystem::path& sidecar, const std::filesystem::path& part,
                                             const DownloadRequest& req);

// Queued on the download's lane: written after the data it describes (temp file + rename),
// and skipped if a write before it failed - a sidecar never claims more than is on disk.
void saveResumeData(LaneWriter& lane, const std::filesystem::path& sidecar, const DownloadRequest& req,
                    nlohmann::json record);

}  // namespace fdl

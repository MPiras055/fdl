#pragma once
// The JSON the daemon, the window, the browser host and scripts exchange (one object per
// line over a local socket, see Server.hpp). Rows, live download info and media lookups.
#include <nlohmann/json_fwd.hpp>

#include "fdl/media/Media.hpp"
#include "fdl/service/Row.hpp"

namespace fdl {

// `detail`: include the segment and connection lists (only the window showing that
// download's progress dialog wants them; they are the bulk of an update).
nlohmann::json infoToJson(const DownloadInfo& i, bool detail);
DownloadInfo infoFromJson(const nlohmann::json& j);

nlohmann::json recordToJson(const DownloadRecord& r);
DownloadRecord recordFromJson(const nlohmann::json& j);

nlohmann::json rowToJson(const Row& r, bool detail);
Row rowFromJson(const nlohmann::json& j);

nlohmann::json mediaInfoToJson(const MediaInfo& m);
MediaInfo mediaInfoFromJson(const nlohmann::json& j);

}  // namespace fdl

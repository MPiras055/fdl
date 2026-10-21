#include "fdl/engine/ResumeStore.hpp"

#include <fstream>

namespace fs = std::filesystem;

namespace fdl {

namespace {

// "media:Generic:246317?token=abc:1200" -> "media:Generic:246317:1200"
std::string withoutQueries(const std::string& key) {
    std::string out;
    for (std::size_t i = 0; i < key.size();) {
        if (key[i] != '?') {
            out += key[i++];
            continue;
        }
        i = key.find(':', i);  // the query runs to the next field
        if (i == std::string::npos) break;
    }
    return out;
}

}  // namespace

std::string resumeKey(const DownloadRequest& req) { return req.resumeKey.empty() ? req.url : req.resumeKey; }

bool sameResumeKey(const std::string& a, const std::string& b) {
    return a == b || (a.starts_with("media:") && b.starts_with("media:") && withoutQueries(a) == withoutQueries(b));
}

std::optional<nlohmann::json> loadResumeData(const fs::path& sidecar, const fs::path& part, const DownloadRequest& req) {
    std::error_code ec;
    if (!fs::exists(sidecar, ec) || !fs::exists(part, ec)) return std::nullopt;
    try {
        std::ifstream f(sidecar, std::ios::binary);
        auto j = nlohmann::json::parse(f);
        std::string key = j.value("key", j.value("url", std::string{}));
        if (!sameResumeKey(key, resumeKey(req))) return std::nullopt;
        return j;
    } catch (const std::exception&) {
        return std::nullopt;  // unreadable: start over
    }
}

void saveResumeData(LaneWriter& lane, const fs::path& sidecar, const DownloadRequest& req, nlohmann::json record) {
    record["version"] = 1;
    record["url"] = req.url;
    record["key"] = resumeKey(req);
    lane.writeFile(sidecar, record.dump());
}

}  // namespace fdl

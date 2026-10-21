#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "fdl/model/Download.hpp"

struct sqlite3;

namespace fdl {

struct DownloadRecord {
    DownloadId id = 0;
    DownloadRequest request;      // id/url duplicated here for convenience
    std::string path;
    std::int64_t size = -1;
    std::int64_t downloaded = 0;
    State state = State::Queued;
    std::string category;
    std::int64_t addedAt = 0;     // unix seconds
    std::int64_t finishedAt = 0;
    std::string error;            // why it failed (kept across restarts)
};

// SQLite-backed download history/queue and key/value settings.
class Store {
public:
    explicit Store(const std::filesystem::path& file);
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    DownloadId nextId();
    void upsert(const DownloadRecord& r);
    void remove(DownloadId id);
    std::optional<DownloadRecord> get(DownloadId id);
    std::vector<DownloadRecord> all();

    void setSetting(const std::string& key, const std::string& value);
    std::optional<std::string> setting(const std::string& key);

private:
    void exec(const char* sql);
    sqlite3* db_ = nullptr;
};

}  // namespace fdl

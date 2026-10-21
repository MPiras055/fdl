#include "fdl/storage/Store.hpp"

#include <sqlite3.h>

#include <ctime>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace fdl {

namespace {

// RAII prepared statement.
class Stmt {
public:
    Stmt(sqlite3* db, const char* sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &s_, nullptr) != SQLITE_OK)
            throw std::runtime_error(std::string("sqlite prepare: ") + sqlite3_errmsg(db));
    }
    ~Stmt() { sqlite3_finalize(s_); }
    Stmt& bind(int i, std::int64_t v) { sqlite3_bind_int64(s_, i, v); return *this; }
    Stmt& bind(int i, const std::string& v) {
        sqlite3_bind_text(s_, i, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
        return *this;
    }
    bool step() {
        int rc = sqlite3_step(s_);
        if (rc != SQLITE_ROW && rc != SQLITE_DONE)
            throw std::runtime_error(std::string("sqlite step: ") + sqlite3_errmsg(sqlite3_db_handle(s_)));
        return rc == SQLITE_ROW;
    }
    std::int64_t i64(int c) { return sqlite3_column_int64(s_, c); }
    std::string text(int c) {
        auto* p = reinterpret_cast<const char*>(sqlite3_column_text(s_, c));
        return p ? p : "";
    }

private:
    sqlite3_stmt* s_ = nullptr;
};

constexpr const char* kSelect =
    "SELECT id, url, path, size, downloaded, status, category, added_at, finished_at, request, error FROM downloads";

DownloadRecord readRow(Stmt& s) {
    DownloadRecord r;
    r.id = s.i64(0);
    try {
        r.request = nlohmann::json::parse(s.text(9)).get<DownloadRequest>();
    } catch (const std::exception&) {
        r.request = DownloadRequest{};  // corrupt row: keep it listed, with what the columns say
    }
    r.request.id = r.id;
    r.request.url = s.text(1);
    r.path = s.text(2);
    r.size = s.i64(3);
    r.downloaded = s.i64(4);
    r.state = stateFromString(s.text(5));
    r.category = s.text(6);
    r.addedAt = s.i64(7);
    r.finishedAt = s.i64(8);
    r.error = s.text(10);
    return r;
}

}  // namespace

Store::Store(const std::filesystem::path& file) {
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    if (sqlite3_open(file.string().c_str(), &db_) != SQLITE_OK) {
        std::string msg = db_ ? sqlite3_errmsg(db_) : "out of memory";
        sqlite3_close(db_);
        throw std::runtime_error("cannot open database: " + msg);
    }
    sqlite3_busy_timeout(db_, 2000);
    exec("PRAGMA journal_mode=WAL");
    exec(R"(CREATE TABLE IF NOT EXISTS downloads(
            id INTEGER PRIMARY KEY,
            url TEXT NOT NULL,
            path TEXT NOT NULL DEFAULT '',
            size INTEGER NOT NULL DEFAULT -1,
            downloaded INTEGER NOT NULL DEFAULT 0,
            status TEXT NOT NULL,
            category TEXT NOT NULL DEFAULT '',
            added_at INTEGER NOT NULL,
            finished_at INTEGER NOT NULL DEFAULT 0,
            request TEXT NOT NULL DEFAULT '{}'))");
    exec("CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)");
    // Columns added later: databases from older versions get them on open.
    bool hasError = false;
    {
        Stmt cols(db_, "PRAGMA table_info(downloads)");
        while (cols.step()) hasError |= cols.text(1) == "error";
    }
    if (!hasError) exec("ALTER TABLE downloads ADD COLUMN error TEXT NOT NULL DEFAULT ''");
}

Store::~Store() { sqlite3_close(db_); }

void Store::exec(const char* sql) {
    char* err = nullptr;
    if (sqlite3_exec(db_, sql, nullptr, nullptr, &err) != SQLITE_OK) {
        std::string msg = err ? err : "?";
        sqlite3_free(err);
        throw std::runtime_error("sqlite: " + msg);
    }
}

DownloadId Store::nextId() {
    Stmt s(db_, "SELECT COALESCE(MAX(id), 0) + 1 FROM downloads");
    s.step();
    return s.i64(0);
}

void Store::upsert(const DownloadRecord& r) {
    Stmt s(db_,
           "INSERT INTO downloads(id, url, path, size, downloaded, status, category, added_at, finished_at, request, error) "
           "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11) "
           "ON CONFLICT(id) DO UPDATE SET url=?2, path=?3, size=?4, downloaded=?5, status=?6, category=?7, "
           "finished_at=?9, request=?10, error=?11");
    auto added = r.addedAt ? r.addedAt : static_cast<std::int64_t>(std::time(nullptr));
    s.bind(1, r.id).bind(2, r.request.url).bind(3, r.path).bind(4, r.size).bind(5, r.downloaded)
        .bind(6, std::string(toString(r.state))).bind(7, r.category).bind(8, added).bind(9, r.finishedAt)
        .bind(10, nlohmann::json(r.request).dump()).bind(11, r.error);
    s.step();
}

void Store::remove(DownloadId id) {
    Stmt s(db_, "DELETE FROM downloads WHERE id = ?1");
    s.bind(1, id).step();
}

std::optional<DownloadRecord> Store::get(DownloadId id) {
    Stmt s(db_, (std::string(kSelect) + " WHERE id = ?1").c_str());
    s.bind(1, id);
    if (!s.step()) return std::nullopt;
    return readRow(s);
}

std::vector<DownloadRecord> Store::all() {
    Stmt s(db_, (std::string(kSelect) + " ORDER BY id").c_str());
    std::vector<DownloadRecord> v;
    while (s.step()) v.push_back(readRow(s));
    return v;
}

void Store::setSetting(const std::string& key, const std::string& value) {
    Stmt s(db_, "INSERT INTO settings(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value=?2");
    s.bind(1, key).bind(2, value).step();
}

std::optional<std::string> Store::setting(const std::string& key) {
    Stmt s(db_, "SELECT value FROM settings WHERE key = ?1");
    s.bind(1, key);
    if (!s.step()) return std::nullopt;
    return s.text(0);
}

}  // namespace fdl

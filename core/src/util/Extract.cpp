#include "fdl/util/Extract.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <cctype>
#include <functional>
#include <optional>
#include <queue>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace fdl {

namespace {

// Longest first so ".tar.gz" wins over ".gz"-style matches.
constexpr const char* kExtensions[] = {".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tar.lz", ".tar.lzma",
                                       ".zip",    ".7z",      ".rar",    ".tar",     ".tgz",    ".tbz",
                                       ".tbz2",   ".txz",     ".tzst"};

std::string lowerName(const fs::path& p) {
    auto s = p.filename().string();
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::size_t archiveExtLength(const fs::path& p) {
    auto name = lowerName(p);
    for (const char* ext : kExtensions) {
        std::string_view e(ext);
        if (name.size() > e.size() && name.compare(name.size() - e.size(), e.size(), e) == 0) return e.size();
    }
    return 0;
}

// Joins an archive entry path onto `dest`, refusing anything that could escape it.
std::optional<fs::path> safeJoin(const fs::path& dest, const char* name) {
    if (!name || !*name) return std::nullopt;
    fs::path p(name);
    if (p.is_absolute() || p.has_root_name() || p.has_root_directory()) return std::nullopt;
    for (const auto& part : p)
        if (part == "..") return std::nullopt;
    return dest / p;
}

struct Reader {
    archive* a = archive_read_new();
    ~Reader() { archive_read_free(a); }
};

struct Writer {
    archive* w = archive_write_disk_new();
    Writer() {
        // No ARCHIVE_EXTRACT_PERM/OWNER: modes go through the umask, no setuid surprises.
        archive_write_disk_set_options(w, ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_SECURE_SYMLINKS |
                                              ARCHIVE_EXTRACT_SECURE_NODOTDOT);
        archive_write_disk_set_standard_lookup(w);
    }
    ~Writer() { archive_write_free(w); }
};

bool openReader(Reader& r, const fs::path& file, bool zipSeekable, std::string& err) {
    if (zipSeekable) {
        archive_read_support_format_zip_seekable(r.a);
    } else {
        archive_read_support_format_all(r.a);
        archive_read_support_filter_all(r.a);
    }
    if (archive_read_open_filename(r.a, file.string().c_str(), 1 << 20) != ARCHIVE_OK) {
        err = archive_error_string(r.a) ? archive_error_string(r.a) : "cannot open archive";
        return false;
    }
    return true;
}

// Writes the current entry of `a` below `dest`. Unsafe entries are skipped.
// `onBlock(bytes)` is called after every data block.
bool writeEntry(archive* a, archive* w, archive_entry* e, const fs::path& dest, ExtractProgress& p,
                const std::function<void(std::size_t)>& onBlock, std::string& err) {
    const char* name = archive_entry_pathname(e);
    auto target = safeJoin(dest, name);
    if (!target) return archive_read_data_skip(a) >= ARCHIVE_WARN;
    if (const char* link = archive_entry_hardlink(e)) {
        auto linkTarget = safeJoin(dest, link);
        if (!linkTarget) return archive_read_data_skip(a) >= ARCHIVE_WARN;
        archive_entry_set_hardlink(e, linkTarget->string().c_str());
    }
    p.setCurrent(name);
    archive_entry_set_pathname(e, target->string().c_str());

    if (archive_write_header(w, e) < ARCHIVE_WARN) {
        err = archive_error_string(w);
        return false;
    }
    const void* buf = nullptr;
    std::size_t size = 0;
    la_int64_t offset = 0;
    for (;;) {
        if (p.cancel) {
            err = "cancelled";
            return false;
        }
        int r = archive_read_data_block(a, &buf, &size, &offset);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            err = archive_error_string(a) ? archive_error_string(a) : "read error";
            return false;
        }
        if (archive_write_data_block(w, buf, size, offset) < ARCHIVE_WARN) {
            err = archive_error_string(w);
            return false;
        }
        onBlock(size);
    }
    if (archive_write_finish_entry(w) < ARCHIVE_WARN) {
        err = archive_error_string(w);
        return false;
    }
    ++p.filesDone;
    return true;
}

// Any format libarchive knows; progress = compressed bytes consumed / archive size.
ExtractResult extractSequential(const fs::path& file, const fs::path& dest, ExtractProgress& p) {
    ExtractResult res;
    Reader r;
    if (!openReader(r, file, false, res.error)) return res;
    Writer w;
    std::error_code ec;
    auto size = static_cast<std::int64_t>(fs::file_size(file, ec));
    p.threads = 1;
    p.total = ec ? -1 : size;
    auto update = [&](std::size_t) {
        auto consumed = archive_filter_bytes(r.a, -1);
        p.done = p.total > 0 ? std::min<std::int64_t>(consumed, p.total) : consumed;
    };
    archive_entry* e = nullptr;
    int rc;
    while ((rc = archive_read_next_header(r.a, &e)) == ARCHIVE_OK || rc == ARCHIVE_WARN) {
        if (!writeEntry(r.a, w.w, e, dest, p, update, res.error)) return res;
        update(0);
    }
    if (rc != ARCHIVE_EOF) {
        res.error = archive_error_string(r.a) ? archive_error_string(r.a) : "corrupt archive";
        return res;
    }
    p.done = p.total.load();
    res.ok = true;
    res.files = p.filesDone;
    return res;
}

// Zip entries are compressed independently, so workers can each open the file, seek to
// their own entries via the central directory and inflate them concurrently.
// Returns nullopt if the archive can't be read this way (caller falls back).
std::optional<ExtractResult> extractZipParallel(const fs::path& file, const fs::path& dest, int threads,
                                                ExtractProgress& p) {
    std::vector<std::int64_t> sizes;
    {
        Reader r;
        std::string err;
        if (!openReader(r, file, true, err)) return std::nullopt;
        archive_entry* e = nullptr;
        int rc;
        while ((rc = archive_read_next_header(r.a, &e)) == ARCHIVE_OK || rc == ARCHIVE_WARN) {
            sizes.push_back(archive_entry_size_is_set(e) ? std::max<la_int64_t>(archive_entry_size(e), 0) : 0);
            archive_read_data_skip(r.a);  // a seek in seekable mode
        }
        if (rc != ARCHIVE_EOF) return std::nullopt;
    }
    std::int64_t total = 0;
    for (auto s : sizes) total += s;
    auto busy = std::count_if(sizes.begin(), sizes.end(), [](auto s) { return s > 0; });
    int n = static_cast<int>(std::clamp<std::int64_t>(threads, 1, std::max<std::int64_t>(1, busy)));
    p.filesTotal = static_cast<int>(sizes.size());
    p.total = total;
    p.threads = n;

    // Longest-processing-time-first: biggest entries to the least loaded worker.
    std::vector<int> owner(sizes.size(), 0);
    std::vector<std::size_t> order(sizes.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](auto a, auto b) { return sizes[a] > sizes[b]; });
    using Load = std::pair<std::int64_t, int>;
    std::priority_queue<Load, std::vector<Load>, std::greater<>> loads;
    for (int k = 0; k < n; ++k) loads.push({0, k});
    for (auto i : order) {
        auto [load, k] = loads.top();
        loads.pop();
        owner[i] = k;
        loads.push({load + sizes[i], k});
    }

    std::mutex errMutex;
    std::string firstError;
    std::atomic<bool> failed{false};
    auto fail = [&](const std::string& e) {
        std::lock_guard lk(errMutex);
        if (firstError.empty()) firstError = e;
        failed = true;
    };
    auto worker = [&](int k) {
        Reader r;
        std::string err;
        if (!openReader(r, file, true, err)) return fail(err);
        Writer w;
        archive_entry* e = nullptr;
        std::size_t i = 0;
        auto count = [&](std::size_t bytes) { p.done += static_cast<std::int64_t>(bytes); };
        int rc;
        while (!failed && (rc = archive_read_next_header(r.a, &e)) >= ARCHIVE_WARN && rc != ARCHIVE_EOF) {
            if (i < owner.size() && owner[i] == k) {
                if (!writeEntry(r.a, w.w, e, dest, p, count, err)) return fail(err);
            } else {
                archive_read_data_skip(r.a);
            }
            ++i;
        }
    };
    std::vector<std::thread> pool;
    for (int k = 1; k < n; ++k) pool.emplace_back(worker, k);
    worker(0);
    for (auto& t : pool) t.join();

    ExtractResult res;
    res.ok = !failed;
    res.error = firstError;
    res.files = p.filesDone;
    return res;
}

}  // namespace

bool isArchive(const fs::path& file) { return archiveExtLength(file) > 0; }

fs::path extractDestination(const fs::path& archive) {
    auto name = archive.filename().string();
    auto stem = name.substr(0, name.size() - archiveExtLength(archive));
    if (stem.empty()) stem = "extracted";
    auto base = archive.parent_path() / stem;
    std::error_code ec;
    if (!fs::exists(base, ec)) return base;
    for (int i = 1;; ++i) {
        auto cand = archive.parent_path() / (stem + " (" + std::to_string(i) + ")");
        if (!fs::exists(cand, ec)) return cand;
    }
}

ExtractResult extractArchive(const fs::path& archive, const fs::path& dest, int threads, ExtractProgress& p) {
    std::error_code ec;
    fs::create_directories(dest, ec);
    if (ec) return {false, "cannot create " + dest.string() + ": " + ec.message(), 0};
    if (threads > 1 && lowerName(archive).ends_with(".zip"))
        if (auto r = extractZipParallel(archive, dest, threads, p)) return *r;
    p.done = 0;
    p.filesDone = 0;
    p.filesTotal = -1;
    return extractSequential(archive, dest, p);
}

}  // namespace fdl

#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>

namespace fdl {

// Shared between the extracting threads and whoever displays progress.
struct ExtractProgress {
    std::atomic<std::int64_t> done{0};
    std::atomic<std::int64_t> total{-1};
    std::atomic<int> filesDone{0};
    std::atomic<int> filesTotal{-1};
    std::atomic<int> threads{1};
    std::atomic<bool> cancel{false};

    void setCurrent(std::string name) {
        std::lock_guard lk(m_);
        current_ = std::move(name);
    }
    std::string current() const {
        std::lock_guard lk(m_);
        return current_;
    }

private:
    mutable std::mutex m_;
    std::string current_;
};

struct ExtractResult {
    bool ok = false;
    std::string error;
    int files = 0;
};

// .zip .7z .rar .tar and compressed tarballs (.tar.gz/.tgz/.tar.bz2/.tar.xz/.tar.zst ...).
bool isArchive(const std::filesystem::path& file);

// "<dir>/<name without archive extension>", made unique if it exists.
std::filesystem::path extractDestination(const std::filesystem::path& archive);

// Unpacks `archive` into `dest` (created if needed). Zip archives are extracted by up to
// `threads` workers in parallel, each with its own reader, entries balanced by size.
// Other formats are inherently sequential (one compressed stream) and use one thread.
// Entry paths that are absolute or contain ".." are rejected (zip-slip).
ExtractResult extractArchive(const std::filesystem::path& archive, const std::filesystem::path& dest,
                             int threads, ExtractProgress& progress);

}  // namespace fdl

#pragma once
// One download's handle on the disk queue: its lane, its file and its failure flag, so
// transfers write without knowing about lanes. Cheap to copy (a few pointers).
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "fdl/io/IoQueue.hpp"

namespace fdl {

class LaneWriter {
public:
    LaneWriter(IoQueue& io, IoQueue::Lane lane, std::shared_ptr<File> file, std::shared_ptr<std::atomic<bool>> failed)
        : io_(&io), lane_(lane), file_(std::move(file)), failed_(std::move(failed)) {}

    // Copies `len` bytes for writing at `offset`. False if the lane is full: pause and retry.
    bool write(std::int64_t offset, const char* data, std::size_t len) {
        return io_->write(lane_, file_, offset, data, len, failed_);
    }
    // Data that is in memory anyway (e.g. a whole HLS fragment): queued even over budget.
    void write(std::int64_t offset, std::string&& data) { io_->write(lane_, file_, offset, std::move(data), failed_, true); }
    // A whole file (temp file + rename), e.g. a sidecar or a parked fragment.
    void writeFile(const std::filesystem::path& path, std::string&& data) {
        io_->writeFile(lane_, path, std::move(data), failed_);
    }
    // Any other disk work, after everything queued before it in this lane.
    void post(std::function<void()> job) { io_->post(lane_, std::move(job)); }
    bool hasRoom() const { return io_->hasRoom(lane_); }

    const std::shared_ptr<File>& file() const { return file_; }
    const std::shared_ptr<std::atomic<bool>>& failed() const { return failed_; }

private:
    IoQueue* io_;
    IoQueue::Lane lane_;
    std::shared_ptr<File> file_;
    std::shared_ptr<std::atomic<bool>> failed_;
};

}  // namespace fdl

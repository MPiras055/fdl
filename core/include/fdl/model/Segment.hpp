#pragma once
#include <cstdint>
#include <optional>
#include <vector>

namespace fdl {

// A byte range [start, end] (inclusive) of the target file. end == -1 means "until EOF"
// (size unknown, single connection only).
struct Segment {
    std::int64_t start = 0;
    std::int64_t end = -1;
    std::int64_t downloaded = 0;

    std::int64_t offset() const { return start + downloaded; }
    std::int64_t length() const { return end < 0 ? -1 : end - start + 1; }
    std::int64_t remaining() const { return end < 0 ? -1 : end - offset() + 1; }
    bool complete() const { return end >= 0 && offset() > end; }
};

// Splits [0, size) into up to `n` equal segments, none smaller than `minSize`.
std::vector<Segment> splitInitial(std::int64_t size, int n, std::int64_t minSize);

// Dynamic segmentation: finds the segment with the most remaining bytes, shrinks it to
// the first half of its remaining bytes and returns the second half as a new segment.
// Returns nullopt if no segment has at least 2*minSize remaining.
std::optional<Segment> splitLargest(std::vector<Segment>& segs, std::int64_t minSize,
                                    std::size_t* splitIndex = nullptr);

}  // namespace fdl

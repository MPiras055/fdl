#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace fdl {

// A byte range [start, end] (inclusive) of the target file plus how much of it is done: the
// snapshot form handed to the GUI, the resume file and the tests. end == -1 means "until EOF"
// (size unknown, single connection only). The engine itself keeps ranges in a SegmentTable.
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

// The engine's working form of a file's segments: 16 bytes each. The segments always tile
// the file from byte 0 in order, so a segment's start is the previous segment's end + 1 and
// is not stored. The table stays small: finished neighbours merge into one, so it holds about
// two entries per live connection however often the file was split.
class SegmentTable {
public:
    struct Span {
        std::int64_t end = -1;  // inclusive; -1 = unknown size
        std::int64_t pos = 0;   // next byte to fetch; pos > end means complete
    };

    void reserve(std::size_t n) { spans_.reserve(n); }
    void clear() {
        spans_.clear();
        done_ = 0;
    }

    // Loads a segment list (any order). False when the pieces don't tile [0, size) exactly
    // or a piece claims more bytes than it has; the table is left empty then.
    bool assign(std::vector<Segment> segs, std::int64_t size);
    // One open-ended or whole-file segment, nothing downloaded.
    void assignWhole(std::int64_t size);

    std::size_t size() const { return spans_.size(); }
    std::int64_t start(std::size_t i) const { return i == 0 ? 0 : spans_[i - 1].end + 1; }
    std::int64_t end(std::size_t i) const { return spans_[i].end; }
    std::int64_t pos(std::size_t i) const { return spans_[i].pos; }
    std::int64_t downloaded(std::size_t i) const { return spans_[i].pos - start(i); }
    std::int64_t remaining(std::size_t i) const { return spans_[i].end < 0 ? -1 : spans_[i].end - spans_[i].pos + 1; }
    bool complete(std::size_t i) const { return spans_[i].end >= 0 && spans_[i].pos > spans_[i].end; }
    bool allComplete() const;
    std::int64_t downloaded() const { return done_; }

    void advance(std::size_t i, std::int64_t n) {
        spans_[i].pos += n;
        done_ += n;
    }
    void rewind(std::size_t i);              // forget what segment i downloaded
    void closeAtPos(std::size_t i);          // unknown size: the stream ended, so this is the end
    bool mergeNext(std::size_t i);           // joins i and i+1 when both are complete

    // Dynamic segmentation: among the segments `active(i)` accepts, takes the one with the
    // most bytes left, shrinks it to the first half of those and inserts the second half
    // right after it. Returns the new segment's index, or nullopt when no candidate has at
    // least 2 * minSize left.
    template <class Active>
    std::optional<std::size_t> splitLargest(std::int64_t minSize, Active&& active) {
        std::size_t best = spans_.size();
        std::int64_t bestRem = 0;
        for (std::size_t i = 0; i < spans_.size(); ++i) {
            if (!active(i)) continue;
            if (auto rem = remaining(i); rem > bestRem) {
                bestRem = rem;
                best = i;
            }
        }
        if (best == spans_.size() || bestRem < 2 * std::max<std::int64_t>(minSize, 1)) return std::nullopt;
        std::int64_t mid = spans_[best].pos + bestRem / 2;
        Span tail{spans_[best].end, mid};
        spans_[best].end = mid - 1;
        spans_.insert(spans_.begin() + static_cast<std::ptrdiff_t>(best) + 1, tail);
        return best + 1;
    }

    Segment view(std::size_t i) const { return {start(i), spans_[i].end, downloaded(i)}; }
    void snapshot(std::vector<Segment>& out) const;

private:
    std::vector<Span> spans_;
    std::int64_t done_ = 0;
};

static_assert(sizeof(SegmentTable::Span) == 16);

}  // namespace fdl

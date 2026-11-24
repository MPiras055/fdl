#include "fdl/model/Segment.hpp"

namespace fdl {

std::vector<Segment> splitInitial(std::int64_t size, int n, std::int64_t minSize) {
    if (size <= 0) return {Segment{0, -1, 0}};  // unknown size: one open-ended segment
    minSize = std::max<std::int64_t>(minSize, 1);
    std::int64_t maxParts = std::max<std::int64_t>(1, size / minSize);
    std::int64_t parts = std::clamp<std::int64_t>(n, 1, maxParts);
    std::vector<Segment> segs;
    segs.reserve(static_cast<std::size_t>(parts));
    std::int64_t base = size / parts, extra = size % parts, pos = 0;
    for (std::int64_t i = 0; i < parts; ++i) {
        std::int64_t len = base + (i < extra ? 1 : 0);
        segs.push_back({pos, pos + len - 1, 0});
        pos += len;
    }
    return segs;
}

bool SegmentTable::assign(std::vector<Segment> segs, std::int64_t size) {
    clear();
    if (segs.empty()) return false;
    std::sort(segs.begin(), segs.end(), [](const Segment& a, const Segment& b) { return a.start < b.start; });
    std::int64_t next = 0;
    spans_.reserve(segs.size());
    for (const Segment& s : segs) {
        bool open = s.end < 0;
        if (s.start != next || s.downloaded < 0 || (open && (segs.size() != 1 || size > 0)) ||
            (!open && (s.end < s.start - 1 || s.downloaded > s.length()))) {
            clear();
            return false;
        }
        spans_.push_back({s.end, s.start + s.downloaded});
        done_ += s.downloaded;
        next = s.end + 1;
    }
    if (size > 0 && next != size) {
        clear();
        return false;
    }
    return true;
}

void SegmentTable::assignWhole(std::int64_t size) {
    clear();
    spans_.push_back({size > 0 ? size - 1 : -1, 0});
}

bool SegmentTable::allComplete() const {
    return !spans_.empty() && std::all_of(spans_.begin(), spans_.end(), [](const Span& s) { return s.end >= 0 && s.pos > s.end; });
}

void SegmentTable::rewind(std::size_t i) {
    done_ -= spans_[i].pos - start(i);
    spans_[i].pos = start(i);
}

void SegmentTable::closeAtPos(std::size_t i) { spans_[i].end = spans_[i].pos - 1; }

bool SegmentTable::mergeNext(std::size_t i) {
    if (i + 1 >= spans_.size() || !complete(i) || !complete(i + 1)) return false;
    spans_[i].end = spans_[i + 1].end;
    spans_[i].pos = spans_[i].end + 1;
    spans_.erase(spans_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
    return true;
}

void SegmentTable::snapshot(std::vector<Segment>& out) const {
    out.clear();
    out.reserve(spans_.size());
    std::int64_t s = 0;
    for (const Span& sp : spans_) {
        out.push_back({s, sp.end, sp.pos - s});
        s = sp.end + 1;
    }
}

}  // namespace fdl

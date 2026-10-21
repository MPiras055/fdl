#include "fdl/model/Segment.hpp"

#include <algorithm>

namespace fdl {

std::vector<Segment> splitInitial(std::int64_t size, int n, std::int64_t minSize) {
    if (size <= 0) return {Segment{0, -1, 0}};  // unknown size: one open-ended segment
    minSize = std::max<std::int64_t>(minSize, 1);
    std::int64_t maxParts = std::max<std::int64_t>(1, size / minSize);
    std::int64_t parts = std::clamp<std::int64_t>(n, 1, maxParts);
    std::vector<Segment> segs;
    segs.reserve(parts);
    std::int64_t base = size / parts, extra = size % parts, pos = 0;
    for (std::int64_t i = 0; i < parts; ++i) {
        std::int64_t len = base + (i < extra ? 1 : 0);
        segs.push_back({pos, pos + len - 1, 0});
        pos += len;
    }
    return segs;
}

std::optional<Segment> splitLargest(std::vector<Segment>& segs, std::int64_t minSize,
                                    std::size_t* splitIndex) {
    std::size_t best = segs.size();
    std::int64_t bestRem = 0;
    for (std::size_t i = 0; i < segs.size(); ++i) {
        auto rem = segs[i].remaining();
        if (rem > bestRem) {
            bestRem = rem;
            best = i;
        }
    }
    if (best == segs.size() || bestRem < 2 * std::max<std::int64_t>(minSize, 1)) return std::nullopt;
    Segment& s = segs[best];
    std::int64_t mid = s.offset() + bestRem / 2;
    Segment tail{mid, s.end, 0};
    s.end = mid - 1;
    if (splitIndex) *splitIndex = best;
    return tail;
}

}  // namespace fdl

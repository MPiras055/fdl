#include "fdl/gui/ui/ConnectionList.hpp"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>

#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/ui/Theme.hpp"

namespace fdl {

void ConnColors::update(const DownloadInfo& i) {
    std::vector<std::int64_t> alive;
    for (std::size_t k = 0; k < i.segments.size() && k < i.conns.size(); ++k)
        if (i.conns[k].active || i.conns[k].retries > 0) alive.push_back(i.segments[k].start);
    std::erase_if(live_, [&](const auto& e) { return std::find(alive.begin(), alive.end(), e.first) == alive.end(); });
    for (std::int64_t start : alive) {
        if (std::any_of(live_.begin(), live_.end(), [&](const auto& e) { return e.first == start; })) continue;
        // The lowest number not in use, so a long download keeps a small, tidy palette.
        int n = 0;
        while (std::any_of(live_.begin(), live_.end(), [&](const auto& e) { return e.second == n; })) ++n;
        live_.push_back({start, n});
    }
}

QColor ConnColors::color(std::int64_t start) const {
    int n = index(start);
    return n < 0 ? QColor() : tokens().spectrum[n % 8];
}

int ConnColors::index(std::int64_t start) const {
    for (const auto& e : live_)
        if (e.first == start) return e.second;
    return -1;
}

void ConnectionList::setInfo(const DownloadInfo& i, const ConnColors& colors) {
    lines_.clear();
    more_ = 0;
    idle_ = true;
    for (std::size_t k = 0; k < i.segments.size() && k < i.conns.size(); ++k) {
        const Segment& s = i.segments[k];
        const ConnInfo& c = i.conns[k];
        if (!c.active && c.retries == 0) continue;
        idle_ = false;
        if (lines_.size() >= kMaxRows) {
            ++more_;
            continue;
        }
        lines_.push_back({colors.index(s.start) + 1, colors.color(s.start), s.start, s.end, s.downloaded, s.length(), c.speed,
                          c.retries, c.active});
    }
    std::sort(lines_.begin(), lines_.end(), [](const Line& a, const Line& b) { return a.from < b.from; });
    updateGeometry();
    update();
}

// Connections go side by side when there is room, so more of them are in view at once.
int ConnectionList::columnsFor(int width) const {
    return std::clamp(width / 400, 1, 3);
}

int ConnectionList::heightForWidth(int w) const {
    const int n = std::max<int>(1, int(lines_.size()));
    const int cols = columnsFor(w);
    return ((n + cols - 1) / cols) * kRowHeight + (more_ ? kRowHeight : 0);
}

QSize ConnectionList::sizeHint() const { return {420, heightForWidth(420)}; }

void ConnectionList::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Tokens& t = tokens();
    QFont mono = font();
    mono.setFamilies({QStringLiteral("monospace")});
    mono.setStyleHint(QFont::Monospace);
    mono.setPointSizeF(font().pointSizeF() * 0.92);
    p.setFont(mono);
    const QFontMetrics fm(mono);
    if (idle_) {
        p.setPen(t.muted);
        p.drawText(rect().adjusted(2, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, tr("No connection is active right now."));
        return;
    }
    const int cols = columnsFor(width());
    const int perCol = (int(lines_.size()) + cols - 1) / cols;
    const int cellW = width() / cols;
    const int numW = fm.horizontalAdvance(QStringLiteral("00")) + 8;
    const int rangeW = fm.horizontalAdvance(QStringLiteral("000.0 GB – 000.0 GB")) + 6;
    const int speedW = fm.horizontalAdvance(QStringLiteral("000.0 MB/s")) + 4;
    const int gap = 14;
    const int cellPad = cols > 1 ? 14 : 0;
    // A narrow cell drops the byte range: the file map above shows where each one works.
    const bool showRange = cellW - cellPad >= numW + rangeW + speedW + gap + 120;
    for (std::size_t n = 0; n < lines_.size(); ++n) {
        const Line& l = lines_[n];
        const int col = int(n) / perCol, rowIdx = int(n) % perCol;
        const QRectF row(col * cellW, rowIdx * kRowHeight, cellW - cellPad, kRowHeight);
        const QColor c = l.color.isValid() ? l.color : t.accent;
        p.setPen(t.muted);
        p.drawText(QRectF(row.left(), row.top(), numW, row.height()), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("%1").arg(l.number, 2, 10, QLatin1Char('0')));
        const double right = row.right() - speedW - (showRange ? rangeW + gap : 0) - gap;
        QRectF track(row.left() + numW, row.center().y() - 3, std::max(30.0, right - row.left() - numW), 6);
        QPainterPath tp;
        tp.addRoundedRect(track, 3, 3);
        p.setPen(Qt::NoPen);
        p.setBrush(t.alt);
        p.drawPath(tp);
        double f = l.length > 0 ? std::clamp(double(l.done) / double(l.length), 0.0, 1.0) : 0.0;
        QRectF fill(track.left(), track.top(), std::max(track.width() * f, 6.0), track.height());
        QPainterPath fp;
        fp.addRoundedRect(fill, 3, 3);
        p.setBrush(l.active ? c : t.warning);
        p.drawPath(fp);
        if (l.active) {  // the write head, with a soft glow
            p.setBrush(withAlpha(c, 0.35));
            p.drawEllipse(QPointF(fill.right(), track.center().y()), 6.0, 6.0);
            p.setBrush(c);
            p.drawEllipse(QPointF(fill.right(), track.center().y()), 3.5, 3.5);
        }
        double x = track.right() + gap;
        if (showRange) {
            p.setPen(t.muted);
            p.drawText(QRectF(x, row.top(), rangeW, row.height()), Qt::AlignRight | Qt::AlignVCenter,
                       l.length > 0 ? QStringLiteral("%1 – %2").arg(humanSize(double(l.from)), humanSize(double(l.to + 1))) : tr("stream"));
            x += rangeW + gap;
        }
        p.setPen(l.active ? t.text : t.warning);
        p.drawText(QRectF(x, row.top(), speedW, row.height()), Qt::AlignRight | Qt::AlignVCenter,
                   l.active ? humanSpeed(l.speed) : tr("retry %1").arg(l.retries));
    }
    if (more_ > 0) {
        p.setPen(t.muted);
        p.drawText(QRectF(0, perCol * kRowHeight, width(), kRowHeight), Qt::AlignLeft | Qt::AlignVCenter,
                   tr("+ %n more connection(s)", "", more_));
    }
}

}  // namespace fdl

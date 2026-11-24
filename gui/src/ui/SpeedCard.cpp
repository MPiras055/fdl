#include "fdl/gui/ui/SpeedCard.hpp"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>

#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/ui/Theme.hpp"

namespace fdl {

void SpeedCard::push(double v, int active) {
    samples_.push_back(std::max(v, 0.0));
    if (samples_.size() > kSamples) samples_.pop_front();
    peak_ = std::max(peak_, samples_.back());
    active_ = active;
    update();
}

void SpeedCard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Tokens& t = tokens();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(t.border);
    p.setBrush(t.base);
    p.drawRoundedRect(r, 10, 10);

    QFont cap = font();
    cap.setPointSizeF(font().pointSizeF() * 0.78);
    cap.setBold(true);
    cap.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
    p.setFont(cap);
    p.setPen(t.muted);
    p.drawText(QRectF(r.left() + 12, r.top() + 8, r.width() - 24, 14), Qt::AlignLeft | Qt::AlignVCenter, tr("TOTAL SPEED"));
    if (active_ > 0) {  // "3 active" pill
        const QString txt = tr("%1 active").arg(active_);
        QFont pf = font();
        pf.setPointSizeF(font().pointSizeF() * 0.78);
        p.setFont(pf);
        const int w = QFontMetrics(pf).horizontalAdvance(txt) + 14;
        QRectF pill(r.right() - 12 - w, r.top() + 7, w, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(t.accentSoft);
        p.drawRoundedRect(pill, 8, 8);
        p.setPen(t.dark ? t.accent.lighter(135) : t.accent);
        p.drawText(pill, Qt::AlignCenter, txt);
    }

    const double now = samples_.empty() ? 0 : samples_.back();
    QFont big = font();
    big.setPointSizeF(font().pointSizeF() * 1.7);
    big.setBold(true);
    p.setFont(big);
    p.setPen(t.text);
    const QString value = now > 0 ? humanSpeed(now) : QStringLiteral("0 B/s");
    p.drawText(QRectF(r.left() + 12, r.top() + 24, r.width() - 24, 30), Qt::AlignLeft | Qt::AlignVCenter, value);

    // Sparkline over the last minute, scaled to its own peak.
    const QRectF area(r.left() + 12, r.top() + 58, r.width() - 24, 34);
    double top = 1;
    for (double v : samples_) top = std::max(top, v);
    if (samples_.size() > 1) {
        const double step = area.width() / double(kSamples - 1);
        const double x0 = area.right() - step * double(samples_.size() - 1);
        QPainterPath line, fill;
        for (std::size_t k = 0; k < samples_.size(); ++k) {
            QPointF pt(x0 + step * double(k), area.bottom() - samples_[k] / top * area.height());
            if (k == 0) {
                line.moveTo(pt);
                fill.moveTo(QPointF(pt.x(), area.bottom()));
                fill.lineTo(pt);
            } else {
                line.lineTo(pt);
                fill.lineTo(pt);
            }
        }
        fill.lineTo(QPointF(area.right(), area.bottom()));
        fill.closeSubpath();
        QLinearGradient g(area.topLeft(), area.bottomLeft());
        g.setColorAt(0, withAlpha(t.accent, 0.38));
        g.setColorAt(1, withAlpha(t.accent, 0.02));
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawPath(fill);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(t.dark ? t.accent.lighter(125) : t.accent, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(line);
    }
    QFont sf = font();
    sf.setPointSizeF(font().pointSizeF() * 0.82);
    p.setFont(sf);
    p.setPen(t.muted);
    p.drawText(QRectF(r.left() + 12, r.bottom() - 20, r.width() - 24, 16), Qt::AlignRight | Qt::AlignVCenter,
               tr("Peak %1").arg(peak_ > 0 ? humanSpeed(peak_) : QStringLiteral("–")));
}

}  // namespace fdl

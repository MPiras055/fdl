#include "fdl/gui/ui/Icons.hpp"

#include <QGuiApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include <cmath>
#include <initializer_list>

#include "fdl/gui/ui/Theme.hpp"

namespace fdl {

namespace {

QPainterPath poly(std::initializer_list<QPointF> pts, bool closed) {
    QPainterPath p;
    bool first = true;
    for (const QPointF& pt : pts) {
        if (first) p.moveTo(pt);
        else p.lineTo(pt);
        first = false;
    }
    if (closed) p.closeSubpath();
    return p;
}

QPainterPath line(double x1, double y1, double x2, double y2) { return poly({{x1, y1}, {x2, y2}}, false); }

QPainterPath rrect(double x, double y, double w, double h, double r) {
    QPainterPath p;
    p.addRoundedRect(QRectF(x, y, w, h), r, r);
    return p;
}

QPainterPath circle(double cx, double cy, double r) {
    QPainterPath p;
    p.addEllipse(QPointF(cx, cy), r, r);
    return p;
}

}  // namespace

void drawIcon(QPainter* p, const QRectF& r, Icon icon, const QColor& color, double stroke) {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->translate(r.center());
    const double s = std::min(r.width(), r.height()) / 24.0;
    p->scale(s, s);
    p->translate(-12, -12);
    QPen pen(color, stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p->setPen(pen);
    p->setBrush(Qt::NoBrush);
    auto stroked = [&](const QPainterPath& path) { p->drawPath(path); };
    auto filled = [&](const QPainterPath& path) {
        p->setBrush(color);
        p->drawPath(path);
        p->setBrush(Qt::NoBrush);
    };
    switch (icon) {
    case Icon::Play: filled(poly({{8, 5}, {19, 12}, {8, 19}}, true)); break;
    case Icon::Pause:
        filled(rrect(6.5, 5, 3.8, 14, 1.2));
        filled(rrect(13.7, 5, 3.8, 14, 1.2));
        break;
    case Icon::StopAll: filled(rrect(6, 6, 12, 12, 2.5)); break;
    case Icon::Trash:
        stroked(line(4, 7, 20, 7));
        stroked(poly({{9, 7}, {9, 4}, {15, 4}, {15, 7}}, false));
        stroked(poly({{6, 7}, {7, 20}, {17, 20}, {18, 7}}, false));
        stroked(line(10.2, 11, 10.2, 16));
        stroked(line(13.8, 11, 13.8, 16));
        break;
    case Icon::Folder: {
        QPainterPath f;
        f.moveTo(3, 7);
        f.lineTo(3, 18);
        f.quadTo(3, 19.5, 4.5, 19.5);
        f.lineTo(19.5, 19.5);
        f.quadTo(21, 19.5, 21, 18);
        f.lineTo(21, 9.5);
        f.quadTo(21, 8, 19.5, 8);
        f.lineTo(11, 8);
        f.lineTo(9, 5);
        f.lineTo(4.5, 5);
        f.quadTo(3, 5, 3, 6.5);
        f.closeSubpath();
        stroked(f);
        break;
    }
    case Icon::Settings:
        stroked(line(4, 7, 20, 7));
        stroked(line(4, 12, 20, 12));
        stroked(line(4, 17, 20, 17));
        p->setBrush(tokens().side);  // knobs sit on the lines
        p->drawEllipse(QPointF(9, 7), 2.4, 2.4);
        p->drawEllipse(QPointF(15.5, 12), 2.4, 2.4);
        p->drawEllipse(QPointF(8, 17), 2.4, 2.4);
        break;
    case Icon::Search:
        stroked(circle(11, 11, 6.2));
        stroked(line(15.6, 15.6, 20, 20));
        break;
    case Icon::Plus:
        stroked(line(12, 5, 12, 19));
        stroked(line(5, 12, 19, 12));
        break;
    case Icon::Bolt: filled(poly({{13.5, 3}, {5.5, 13.5}, {11.5, 13.5}, {10.5, 21}, {18.5, 10.5}, {12.5, 10.5}}, true)); break;
    case Icon::Download:
        stroked(line(12, 4, 12, 15));
        stroked(poly({{7, 10.5}, {12, 15.5}, {17, 10.5}}, false));
        stroked(line(5, 19.5, 19, 19.5));
        break;
    case Icon::Check: stroked(poly({{5, 12.5}, {10, 17.5}, {19, 7}}, false)); break;
    case Icon::Alert:
        stroked(line(12, 5.5, 12, 13.5));
        filled(circle(12, 18, 1.3));
        break;
    case Icon::Clock:
        stroked(circle(12, 12, 8.5));
        stroked(poly({{12, 7}, {12, 12}, {15.5, 14}}, false));
        break;
    case Icon::Grid:
        stroked(rrect(4, 4, 6.5, 6.5, 1.6));
        stroked(rrect(13.5, 4, 6.5, 6.5, 1.6));
        stroked(rrect(4, 13.5, 6.5, 6.5, 1.6));
        stroked(rrect(13.5, 13.5, 6.5, 6.5, 1.6));
        break;
    case Icon::Film:
        stroked(rrect(4, 5, 16, 14, 2.2));
        stroked(line(8.5, 5, 8.5, 19));
        stroked(line(15.5, 5, 15.5, 19));
        stroked(line(4, 9.5, 8.5, 9.5));
        stroked(line(4, 14.5, 8.5, 14.5));
        stroked(line(15.5, 9.5, 20, 9.5));
        stroked(line(15.5, 14.5, 20, 14.5));
        break;
    case Icon::Music:
        stroked(poly({{9, 17}, {9, 5.5}, {19, 3.5}, {19, 15}}, false));
        stroked(circle(6.8, 17.3, 2.6));
        stroked(circle(16.8, 15.3, 2.6));
        break;
    case Icon::FileText:
        stroked(poly({{6, 3.5}, {13.5, 3.5}, {18.5, 8.5}, {18.5, 20.5}, {6, 20.5}}, true));
        stroked(poly({{13.5, 3.5}, {13.5, 8.5}, {18.5, 8.5}}, false));
        stroked(line(9, 13, 15.5, 13));
        stroked(line(9, 16.5, 15.5, 16.5));
        break;
    case Icon::Archive:
        stroked(rrect(3.5, 4, 17, 5, 1.6));
        stroked(poly({{5, 9}, {5, 19}, {19, 19}, {19, 9}}, false));
        stroked(line(10, 13, 14, 13));
        break;
    case Icon::Box:
        stroked(poly({{12, 3}, {20, 7.5}, {20, 16.5}, {12, 21}, {4, 16.5}, {4, 7.5}}, true));
        stroked(poly({{4, 7.5}, {12, 12}, {20, 7.5}}, false));
        stroked(line(12, 12, 12, 21));
        break;
    case Icon::Image:
        stroked(rrect(4, 5, 16, 14, 2.2));
        stroked(circle(9, 10, 1.6));
        stroked(poly({{4, 17}, {9.5, 12.5}, {14, 16}, {17, 13.5}, {20, 16.5}}, false));
        break;
    case Icon::Moon: {
        QPainterPath m = circle(12, 12, 8).subtracted(circle(16.5, 8.5, 7));
        stroked(m);
        break;
    }
    case Icon::Sun:
        stroked(circle(12, 12, 4));
        for (int k = 0; k < 8; ++k) {
            const double a = k * M_PI / 4;
            stroked(line(12 + 7 * std::cos(a), 12 + 7 * std::sin(a), 12 + 9.5 * std::cos(a), 12 + 9.5 * std::sin(a)));
        }
        break;
    case Icon::Close:
        stroked(line(6, 6, 18, 18));
        stroked(line(18, 6, 6, 18));
        break;
    case Icon::ChevronUp: stroked(poly({{6, 15}, {12, 9}, {18, 15}}, false)); break;
    case Icon::ChevronDown: stroked(poly({{6, 9}, {12, 15}, {18, 9}}, false)); break;
    case Icon::Link:
        stroked(poly({{10, 14}, {14, 10}}, false));
        stroked(poly({{11.5, 7.5}, {13.5, 5.5}, {18.5, 10.5}, {16.5, 12.5}}, false));
        stroked(poly({{12.5, 16.5}, {10.5, 18.5}, {5.5, 13.5}, {7.5, 11.5}}, false));
        break;
    }
    p->restore();
}

namespace {

// Paints at draw time, so the colours are those of the theme in use right now.
class GlyphEngine : public QIconEngine {
public:
    GlyphEngine(Icon i, bool onAccent) : icon_(i), onAccent_(onAccent) {}
    QIconEngine* clone() const override { return new GlyphEngine(icon_, onAccent_); }

    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        const Tokens& t = tokens();
        QColor c = withAlpha(t.text, 0.86);
        if (state == QIcon::On) c = t.dark ? t.accent.lighter(135) : t.accent;  // a checked button
        if (mode == QIcon::Disabled) c = withAlpha(t.muted, 0.5);
        else if (mode == QIcon::Selected) c = t.dark ? t.accent.lighter(135) : t.accent;
        else if (mode == QIcon::Active) c = t.text;
        if (onAccent_) c = mode == QIcon::Disabled ? withAlpha(t.accentText, 0.5) : t.accentText;
        drawIcon(p, rect, icon_, c);
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        QPixmap pm((size * scale).expandedTo(QSize(1, 1)));
        pm.setDevicePixelRatio(scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }

private:
    Icon icon_;
    bool onAccent_;
};

}  // namespace

QIcon icon(Icon i, bool onAccent) { return QIcon(new GlyphEngine(i, onAccent)); }

Icon categoryIcon(const QString& name) {
    const QString n = name.toLower();
    if (n.contains(QStringLiteral("video"))) return Icon::Film;
    if (n.contains(QStringLiteral("music")) || n.contains(QStringLiteral("audio"))) return Icon::Music;
    if (n.contains(QStringLiteral("doc"))) return Icon::FileText;
    if (n.contains(QStringLiteral("compress")) || n.contains(QStringLiteral("archive"))) return Icon::Archive;
    if (n.contains(QStringLiteral("program")) || n.contains(QStringLiteral("app")) || n.contains(QStringLiteral("software"))) return Icon::Box;
    if (n.contains(QStringLiteral("image")) || n.contains(QStringLiteral("picture")) || n.contains(QStringLiteral("photo"))) return Icon::Image;
    return Icon::Folder;
}

void BrandMark::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Tokens& t = tokens();
    QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(Qt::NoPen);
    p.setBrush(t.accent);
    p.drawRoundedRect(r, r.width() * 0.28, r.width() * 0.28);
    drawIcon(&p, r.adjusted(r.width() * 0.2, r.height() * 0.2, -r.width() * 0.2, -r.height() * 0.2), Icon::Download, t.accentText, 2.2);
}

}  // namespace fdl

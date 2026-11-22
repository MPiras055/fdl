#include "fdl/gui/app/DownloadModel.hpp"

#include <QApplication>
#include <algorithm>
#include <QDateTime>
#include <QFileInfo>
#include <QAbstractItemView>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include "fdl/gui/app/Format.hpp"

namespace fdl {

QString stateText(State s) {
    switch (s) {
    case State::Queued: return QObject::tr("Queued");
    case State::Probing: return QObject::tr("Connecting");
    case State::Downloading: return QObject::tr("Downloading");
    case State::Paused: return QObject::tr("Paused");
    case State::Completed: return QObject::tr("Complete");
    case State::Failed: return QObject::tr("Error");
    case State::Extracting: return QObject::tr("Extracting");
    }
    return {};
}

int DownloadModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(rows_.size()); }
int DownloadModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant DownloadModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
    case Name: return tr("File name");
    case Size: return tr("Size");
    case Progress: return tr("Progress");
    case Status: return tr("Status");
    case Speed: return tr("Speed");
    case Eta: return tr("Time left");
    case Added: return tr("Added");
    default: return {};
    }
}

QVariant DownloadModel::data(const QModelIndex& index, int role) const {
    const Row* r = at(index.row());
    if (!r) return {};
    const auto& i = r->info;
    double fraction = i.size > 0 ? double(i.downloaded) / double(i.size) : (i.state == State::Completed ? 1.0 : 0.0);
    if (i.state == State::Extracting)
        fraction = i.extract.total > 0 ? double(i.extract.done) / double(i.extract.total) : 0.0;
    switch (role) {
    case IdRole: return QVariant::fromValue<qint64>(r->rec.id);
    case StateRole: return int(i.state);
    case CategoryRole: return QString::fromStdString(r->rec.category);
    case FractionRole: return fraction;
    case DetailRole: return detailText(*r);
    case AddedRole: return QVariant::fromValue<qint64>(r->rec.addedAt);
    case Qt::ToolTipRole:
        if (i.state == State::Failed) return QString::fromStdString(i.error);
        if (!i.note.empty()) return QString::fromStdString(i.note);
        return QString::fromStdString(i.url);
    case Qt::TextAlignmentRole:
        if (index.column() == Size || index.column() == Speed) return int(Qt::AlignRight | Qt::AlignVCenter);
        return {};
    case Qt::DisplayRole: break;
    default: return {};
    }
    switch (index.column()) {
    case Name: {
        if (!i.fileName.empty()) return QString::fromStdString(i.fileName);
        if (!r->rec.path.empty()) return QFileInfo(QString::fromStdString(r->rec.path)).fileName();
        return QString::fromStdString(i.url);
    }
    case Size: return humanSize(double(i.size));
    case Progress:
        if (i.state == State::Extracting)
            return QStringLiteral("%1 %2%").arg(i.extract.phase.empty() ? tr("Extracting") : QString::fromStdString(i.extract.phase))
                .arg(fraction * 100, 0, 'f', 1);
        return QStringLiteral("%1%").arg(fraction * 100, 0, 'f', 1);
    case Status: {
        auto s = stateText(i.state);
        if (i.state == State::Failed && !i.error.empty()) s += QStringLiteral(": ") + QString::fromStdString(i.error);
        if (i.state == State::Downloading && i.maxConnections > 1)
            s += tr(" (%1/%2 connections)").arg(i.activeConnections).arg(i.targetConnections);
        if (!i.note.empty() && (i.state == State::Downloading || i.state == State::Probing))
            s += QStringLiteral(" — ") + QString::fromStdString(i.note);
        if (i.state == State::Extracting && !i.extract.phase.empty())
            s = QString::fromStdString(i.extract.phase);
        else if (i.state == State::Extracting)
            s += tr(" (%n thread(s))", "", i.extract.threads);
        if (i.state == State::Completed && i.extract.active && i.extract.phase.empty())
            s += i.extract.error.empty() ? tr(", extracted")
                                         : tr(", extraction failed: %1").arg(QString::fromStdString(i.extract.error));
        return s;
    }
    case Speed: return humanSpeed(i.state == State::Extracting ? i.extract.speed : i.speed);
    case Eta:
        if (i.state == State::Extracting && i.extract.phase.empty() && i.extract.speed > 1 && i.extract.total > 0)
            return humanDuration(double(i.extract.total - i.extract.done) / i.extract.speed);
        return i.state == State::Downloading ? humanDuration(i.eta) : QString();
    case Added: return QDateTime::fromSecsSinceEpoch(r->rec.addedAt).toString(QStringLiteral("yyyy-MM-dd hh:mm"));
    default: return {};
    }
}

void DownloadModel::addRecord(const DownloadRecord& r) {
    if (index_.contains(r.id)) return;
    beginInsertRows({}, int(rows_.size()), int(rows_.size()));
    Row row;
    row.rec = r;
    row.info.id = r.id;
    row.info.url = r.request.url;
    row.info.path = r.path;
    row.info.fileName = r.path.empty() ? r.request.fileName : QFileInfo(QString::fromStdString(r.path)).fileName().toStdString();
    row.info.size = r.size;
    row.info.downloaded = r.downloaded;
    row.info.state = r.state;
    row.info.error = r.error;
    index_[r.id] = int(rows_.size());
    rows_.push_back(std::move(row));
    endInsertRows();
}

Row* DownloadModel::apply(const DownloadInfo& i) {
    auto it = index_.find(i.id);
    if (it == index_.end()) return nullptr;
    Row& r = rows_[*it];
    std::int64_t oldSize = r.info.size, oldDone = r.info.downloaded;
    r.info = i;
    if (i.size < 0 && i.downloaded == 0 && i.state != State::Completed) {
        // No numbers yet (not started this session, or still connecting): keep what we
        // restored from the database instead of flashing back to 0%.
        r.info.size = oldSize;
        r.info.downloaded = oldDone;
    }
    r.rec.size = r.info.size;
    r.rec.downloaded = r.info.downloaded;
    r.rec.state = i.state;
    emit dataChanged(index(*it, 0), index(*it, ColumnCount - 1));
    emit rowChanged(i.id);
    return &r;
}

void DownloadModel::removeId(DownloadId id) {
    auto it = index_.find(id);
    if (it == index_.end()) return;
    int row = *it;
    beginRemoveRows({}, row, row);
    rows_.erase(rows_.begin() + row);
    index_.clear();
    for (int k = 0; k < int(rows_.size()); ++k) index_[rows_[k].rec.id] = k;
    endRemoveRows();
}

Row* DownloadModel::find(DownloadId id) {
    auto it = index_.find(id);
    return it == index_.end() ? nullptr : &rows_[*it];
}

QString detailText(const Row& r) {
    const auto& i = r.info;
    const QString dot = QStringLiteral("  ·  ");
    double fraction = i.size > 0 ? double(i.downloaded) / double(i.size) : 0.0;
    auto pct = [&] { return QStringLiteral("%1%").arg(fraction * 100, 0, 'f', 0); };
    auto sizes = [&] {
        return i.size > 0 ? QObject::tr("%1 of %2").arg(humanSize(double(i.downloaded)), humanSize(double(i.size)))
                          : humanSize(double(i.downloaded));
    };
    switch (i.state) {
    case State::Queued: return QObject::tr("Waiting in queue");
    case State::Probing: return i.note.empty() ? QObject::tr("Connecting…") : QObject::tr("Connecting…") + dot + QString::fromStdString(i.note);
    case State::Downloading: {
        QStringList parts;
        if (i.size > 0) parts << pct();
        parts << sizes();
        if (i.speed > 0) parts << humanSpeed(i.speed);
        if (auto eta = humanDuration(i.eta); !eta.isEmpty()) parts << QObject::tr("%1 left").arg(eta);
        if (i.maxConnections > 1 && i.activeConnections > 0) parts << QObject::tr("%n connection(s)", "", i.activeConnections);
        if (!i.note.empty()) parts << QString::fromStdString(i.note);
        return parts.join(dot);
    }
    case State::Paused: return i.downloaded > 0 ? QObject::tr("Paused") + dot + sizes() : QObject::tr("Paused");
    case State::Failed: return i.error.empty() ? QObject::tr("Failed") : QString::fromStdString(i.error);
    case State::Extracting: {
        double f = i.extract.total > 0 ? double(i.extract.done) / double(i.extract.total) : 0.0;
        QString what = i.extract.phase.empty() ? QObject::tr("Extracting") : QString::fromStdString(i.extract.phase);
        QString out = what + dot + QStringLiteral("%1%").arg(f * 100, 0, 'f', 0);
        if (i.extract.speed > 1) out += dot + humanSpeed(i.extract.speed);
        return out;
    }
    case State::Completed: {
        QStringList parts;
        if (i.size > 0) parts << humanSize(double(i.size));
        if (r.rec.finishedAt > 0)
            parts << QDateTime::fromSecsSinceEpoch(r.rec.finishedAt).toString(QStringLiteral("d MMM, hh:mm"));
        if (i.extract.active && i.extract.phase.empty())
            parts << (i.extract.error.empty() ? QObject::tr("extracted")
                                              : QObject::tr("extraction failed: %1").arg(QString::fromStdString(i.extract.error)));
        return parts.join(dot);
    }
    }
    return {};
}

QRect DownloadDelegate::buttonRect(const QRect& card) { return QRect(card.right() - 52, card.center().y() - 18, 36, 36); }

namespace {
QColor stateColor(State s, const QPalette& pal) {
    switch (s) {
    case State::Completed: return QColor(QStringLiteral("#2fb36b"));
    case State::Failed: return QColor(QStringLiteral("#e5484d"));
    case State::Paused: case State::Queued: return pal.placeholderText().color();
    default: return pal.highlight().color();
    }
}

// What kind of file it is, for the badge: its extension in the colour of its kind.
struct Kind {
    QString label;
    QColor color;
};
Kind kindOf(const QString& name) {
    QString ext = QFileInfo(name).suffix().toLower();
    auto in = [&](std::initializer_list<const char*> l) {
        for (auto* e : l)
            if (ext == QLatin1String(e)) return true;
        return false;
    };
    QColor c;
    if (in({"mp4", "mkv", "webm", "avi", "mov", "m4v", "flv", "wmv", "ts", "mpg", "mpeg"})) c = QColor("#8b5cf6");
    else if (in({"mp3", "m4a", "flac", "ogg", "opus", "wav", "aac", "wma"})) c = QColor("#ec4899");
    else if (in({"zip", "rar", "7z", "tar", "gz", "xz", "bz2", "zst", "iso", "tgz"})) c = QColor("#f59e0b");
    else if (in({"pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "odt", "ods", "txt", "epub"})) c = QColor("#3b82f6");
    else if (in({"exe", "msi", "dmg", "pkg", "deb", "rpm", "appimage", "apk", "sh", "flatpakref"})) c = QColor("#10b981");
    else c = QColor("#64748b");
    return {ext.isEmpty() ? QStringLiteral("FILE") : ext.left(4).toUpper(), c};
}
}  // namespace

void DownloadDelegate::paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QPalette pal = QApplication::palette();  // the view's own palette is made transparent by the stylesheet
    const auto state = State(idx.data(DownloadModel::StateRole).toInt());
    const bool selected = opt.state & QStyle::State_Selected;
    const bool hover = opt.state & QStyle::State_MouseOver;
    QRectF card = QRectF(opt.rect).adjusted(0, 3, 0, -3);
    const QColor accentUi = pal.highlight().color();

    QColor bg = pal.base().color();
    if (selected) bg = QColor::fromRgbF(bg.redF() * 0.84 + accentUi.redF() * 0.16, bg.greenF() * 0.84 + accentUi.greenF() * 0.16,
                                        bg.blueF() * 0.84 + accentUi.blueF() * 0.16);
    else if (hover) bg = pal.alternateBase().color();
    p->setPen(selected ? QPen(accentUi, 2) : QPen(pal.mid().color(), 1));
    p->setBrush(bg);
    p->drawRoundedRect(card.adjusted(1, 1, -1, -1), 10, 10);
    if (selected) {  // accent stripe on the left edge
        p->setPen(Qt::NoPen);
        p->setBrush(accentUi);
        p->drawRoundedRect(QRectF(card.left() + 1, card.top() + 12, 4, card.height() - 24), 2, 2);
    }

    // badge: the file's kind (extension, in the colour of its kind), with a dot for the state
    QColor accent = stateColor(state, pal);
    Kind kind = kindOf(idx.data(Qt::DisplayRole).toString());
    QRectF badge(card.left() + 16, card.center().y() - 20, 42, 40);
    QColor soft = kind.color;
    soft.setAlpha(state == State::Completed || state == State::Downloading ? 60 : 36);
    p->setPen(Qt::NoPen);
    p->setBrush(soft);
    p->drawRoundedRect(badge, 10, 10);
    p->setPen(kind.color);
    QFont gf = opt.font;
    gf.setBold(true);
    gf.setPointSizeF(opt.font.pointSizeF() * (kind.label.size() > 3 ? 0.72 : 0.82));
    p->setFont(gf);
    p->drawText(badge, Qt::AlignCenter, kind.label);
    QRectF dot(badge.right() - 9, badge.bottom() - 9, 14, 14);
    p->setPen(QPen(bg, 2));
    p->setBrush(accent);
    p->drawEllipse(dot);
    p->setPen(Qt::white);
    QFont df2 = opt.font;
    df2.setBold(true);
    df2.setPointSizeF(opt.font.pointSizeF() * 0.6);
    p->setFont(df2);
    QString mark = state == State::Completed ? QStringLiteral("✓") : state == State::Failed ? QStringLiteral("!")
                   : state == State::Paused ? QStringLiteral("‖") : state == State::Queued ? QStringLiteral("…") : QStringLiteral("↓");
    p->drawText(dot, Qt::AlignCenter, mark);

    const QRect btn = buttonRect(card.toRect());
    qreal left = badge.right() + 16, right = btn.left() - 10;

    // name + detail
    QFont nf = opt.font;
    nf.setBold(true);
    nf.setPointSizeF(opt.font.pointSizeF() * 1.05);
    p->setFont(nf);
    p->setPen(pal.text().color());
    QRectF nameRect(left, card.top() + 11, right - left, 22);
    p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(nf).elidedText(idx.data(Qt::DisplayRole).toString(), Qt::ElideMiddle, int(nameRect.width())));
    QFont df = opt.font;
    df.setPointSizeF(opt.font.pointSizeF() * 0.92);
    p->setFont(df);
    p->setPen(state == State::Failed ? QColor(QStringLiteral("#e5484d")) : pal.placeholderText().color());
    QRectF detRect(left, card.top() + 34, right - left, 18);
    p->drawText(detRect, Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(df).elidedText(idx.data(DownloadModel::DetailRole).toString(), Qt::ElideRight, int(detRect.width())));

    // progress bar
    if (state != State::Completed && state != State::Failed) {
        QRectF track(left, card.bottom() - 14, right - left, 5);
        QPainterPath tp;
        tp.addRoundedRect(track, 2.5, 2.5);
        p->setPen(Qt::NoPen);
        p->setBrush(pal.alternateBase());
        p->drawPath(tp);
        double f = std::clamp(idx.data(DownloadModel::FractionRole).toDouble(), 0.0, 1.0);
        if (f > 0) {
            QPainterPath fp;
            fp.addRoundedRect(QRectF(track.left(), track.top(), std::max(track.width() * f, 5.0), track.height()), 2.5, 2.5);
            p->setBrush(accent);
            p->drawPath(fp);
        }
    }

    // action button: pause / resume / open folder
    QString glyph;
    if (state == State::Downloading || state == State::Probing || state == State::Queued) glyph = QStringLiteral("❚❚");
    else if (state == State::Paused || state == State::Failed) glyph = QStringLiteral("▶");
    else if (state == State::Completed) glyph = QStringLiteral("📂");
    if (!glyph.isEmpty()) {
        p->setPen(Qt::NoPen);
        p->setBrush(pal.alternateBase().color());
        p->drawEllipse(btn);
        QFont bf = opt.font;
        bf.setPointSizeF(opt.font.pointSizeF() * (glyph == QStringLiteral("📂") ? 1.0 : 0.8));
        p->setFont(bf);
        p->setPen(pal.text().color());
        p->drawText(btn, Qt::AlignCenter, glyph);
    }
    p->restore();
}

bool DownloadDelegate::editorEvent(QEvent* e, QAbstractItemModel*, const QStyleOptionViewItem& opt, const QModelIndex& idx) {
    if (e->type() != QEvent::MouseButtonRelease) return false;
    auto* me = static_cast<QMouseEvent*>(e);
    if (me->button() != Qt::LeftButton) return false;
    QRect card = opt.rect.adjusted(0, 3, 0, -3);
    if (!buttonRect(card).contains(me->pos())) return false;
    emit actionClicked(idx.data(DownloadModel::IdRole).toLongLong());
    return true;
}

bool DownloadDelegate::helpEvent(QHelpEvent* e, QAbstractItemView* view, const QStyleOptionViewItem& opt, const QModelIndex& idx) {
    if (e->type() != QEvent::ToolTip) return false;
    QRect card = opt.rect.adjusted(0, 3, 0, -3);
    if (buttonRect(card).contains(e->pos())) {
        auto st = State(idx.data(DownloadModel::StateRole).toInt());
        QString tip = st == State::Completed ? QObject::tr("Show in folder")
                      : st == State::Paused || st == State::Failed ? QObject::tr("Resume") : QObject::tr("Pause");
        QToolTip::showText(e->globalPos(), tip, view);
        return true;
    }
    QToolTip::showText(e->globalPos(), idx.data(Qt::ToolTipRole).toString(), view);
    return true;
}

void ProgressDelegate::paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const {
    QStyleOptionProgressBar bar;
    bar.rect = opt.rect.adjusted(2, 3, -2, -3);
    bar.minimum = 0;
    bar.maximum = 1000;
    bar.progress = int(idx.data(DownloadModel::FractionRole).toDouble() * 1000);
    bar.text = idx.data().toString();
    bar.textVisible = true;
    bar.state = opt.state | QStyle::State_Horizontal;
    if (opt.state & QStyle::State_Selected) p->fillRect(opt.rect, opt.palette.highlight());
    QApplication::style()->drawControl(QStyle::CE_ProgressBar, &bar, p);
}

}  // namespace fdl

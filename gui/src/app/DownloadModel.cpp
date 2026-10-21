#include "fdl/gui/app/DownloadModel.hpp"

#include <QApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QPainter>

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

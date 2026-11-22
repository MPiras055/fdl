#pragma once
#include <QAbstractTableModel>
#include <QHash>
#include <QStyledItemDelegate>
#include <QRect>

#include <vector>

#include "fdl/storage/Store.hpp"

namespace fdl {

struct Row {
    DownloadRecord rec;  // persisted part
    DownloadInfo info;   // live part from the engine
};

class DownloadModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Name, Size, Progress, Status, Speed, Eta, Added, ColumnCount };
    enum Role { IdRole = Qt::UserRole + 1, StateRole, CategoryRole, FractionRole, DetailRole, AddedRole };

    using QAbstractTableModel::QAbstractTableModel;

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;

    void addRecord(const DownloadRecord& r);
    // Merges an engine event into the row; returns the row (nullptr if unknown id).
    Row* apply(const DownloadInfo& i);
    void removeId(DownloadId id);

    Row* find(DownloadId id);
    const Row* at(int row) const { return row >= 0 && row < int(rows_.size()) ? &rows_[row] : nullptr; }
    const std::vector<Row>& rows() const { return rows_; }

signals:
    void rowChanged(fdl::DownloadId id);

private:
    std::vector<Row> rows_;
    QHash<DownloadId, int> index_;
};

// One line of text about the download's progress or outcome ("45% · 120 MB of 270 MB · 5 MB/s · 1 min left").
QString detailText(const Row& r);

// Draws a download as a card: state badge, name, progress line and bar, and a button to
// pause/resume (or open the folder when finished) that reports clicks as actionClicked().
class DownloadDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {200, 74}; }
    bool editorEvent(QEvent* e, QAbstractItemModel* m, const QStyleOptionViewItem& opt, const QModelIndex& idx) override;
    bool helpEvent(QHelpEvent* e, QAbstractItemView* view, const QStyleOptionViewItem& opt, const QModelIndex& idx) override;

signals:
    void actionClicked(fdl::DownloadId id);

private:
    static QRect buttonRect(const QRect& card);
};

// Draws the Progress column as a progress bar (the details tables).
class ProgressDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override;
};

QString stateText(State s);

}  // namespace fdl

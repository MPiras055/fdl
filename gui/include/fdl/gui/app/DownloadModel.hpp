#pragma once
#include <QAbstractTableModel>
#include <QHash>
#include <QStyledItemDelegate>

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
    enum Role { IdRole = Qt::UserRole + 1, StateRole, CategoryRole, FractionRole };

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

// Draws the Progress column as a progress bar.
class ProgressDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override;
};

QString stateText(State s);

}  // namespace fdl

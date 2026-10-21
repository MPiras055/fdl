#pragma once
#include <QDialog>
#include <QWidget>

#include "fdl/model/Download.hpp"

class QCheckBox;
class QGroupBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QTableWidget;

namespace fdl {

// Map of the whole file: what each segment has downloaded, plus a marker at the write
// position of every connection that is currently receiving.
class SegmentBar : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    void setInfo(std::int64_t size, std::vector<Segment> segs, std::vector<ConnInfo> conns);
    QSize sizeHint() const override { return {400, 26}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::int64_t size_ = -1;
    std::vector<Segment> segs_;
    std::vector<ConnInfo> conns_;
};

class ProgressDialog : public QDialog {
    Q_OBJECT
public:
    explicit ProgressDialog(DownloadId id, QWidget* parent = nullptr);
    DownloadId id() const { return id_; }
    void update(const DownloadInfo& i);

signals:
    void pauseRequested(fdl::DownloadId id);
    void resumeRequested(fdl::DownloadId id);

private:
    void updateConnections(const DownloadInfo& i);
    void updateExtraction(const DownloadInfo& i);

    DownloadId id_;
    State state_ = State::Queued;
    DownloadInfo last_;
    QLabel *url_, *status_, *size_, *done_, *speed_, *eta_, *resumable_, *connections_;
    QProgressBar* overall_;
    QWidget* details_;
    SegmentBar* bar_;
    QTableWidget* table_;
    QCheckBox* showFinished_;
    QGroupBox* extractBox_;
    QProgressBar* extractBar_;
    QLabel *extractFile_, *extractFiles_, *extractThreads_, *extractSpeed_, *extractDest_;
    QPushButton *toggle_, *detailsBtn_, *openFolder_;
};

}  // namespace fdl

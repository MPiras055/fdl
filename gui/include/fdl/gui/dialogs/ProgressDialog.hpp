#pragma once
#include <QDialog>
#include <QWidget>

#include <chrono>
#include <deque>

#include "fdl/gui/ui/ConnectionList.hpp"
#include "fdl/model/Download.hpp"

class QGridLayout;
class QGroupBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QTimer;

namespace fdl {

class ElidedLabel;

// Map of the whole file: what each segment has downloaded, plus a marker at the write
// position of every connection that is currently receiving.
class SegmentBar : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    void setInfo(std::int64_t size, const std::vector<Segment>& segs, const std::vector<ConnInfo>& conns, const ConnColors& colors);
    QSize sizeHint() const override { return {400, 22}; }
    QSize minimumSizeHint() const override { return {80, 22}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::int64_t size_ = -1;
    std::vector<Segment> segs_;
    std::vector<ConnInfo> conns_;
    std::vector<QColor> colors_;  // per segment; invalid = not a live connection
};

// Steam-style network graph: one bar per second of the transfer rate, newest on the right,
// scaled to the peak, with the current, average and peak rate written over it.
class SpeedGraph : public QWidget {
    Q_OBJECT
public:
    static constexpr std::size_t kSeconds = 90;
    explicit SpeedGraph(QWidget* parent = nullptr) : QWidget(parent) { setMinimumHeight(96); }
    void push(double bytesPerSecond);   // call once a second
    void reset() {
        samples_.clear();
        peak_ = 0;
        update();
    }
    double average(std::size_t seconds) const;  // over the last `seconds` samples
    QSize sizeHint() const override { return {400, 110}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::deque<double> samples_;
    double peak_ = 0;
};

// Live view of one download. The engine reports ~4 times a second; update() only keeps the
// latest snapshot and a timer repaints at most that often - and not at all while the
// window is hidden - so watching a download can never slow the application down.
class ProgressDialog : public QDialog {
    Q_OBJECT
public:
    explicit ProgressDialog(DownloadId id, QWidget* parent = nullptr);
    DownloadId id() const { return id_; }
    void update(const DownloadInfo& i);

signals:
    void pauseRequested(fdl::DownloadId id);
    void resumeRequested(fdl::DownloadId id);
    void showFolderRequested(fdl::DownloadId id);

protected:
    void showEvent(QShowEvent* e) override;

private:
    void refresh();
    void tickSecond();
    void refreshExtraction(const DownloadInfo& i);
    QLabel* makeStat(QGridLayout* grid, int column, const QString& caption);

    DownloadId id_;
    State state_ = State::Queued;
    DownloadInfo last_;
    bool dirty_ = false;
    QTimer *timer_, *second_;
    SpeedGraph* graph_;
    std::chrono::steady_clock::time_point lastStats_{};
    ElidedLabel *title_, *status_, *url_;
    QLabel *speed_, *eta_, *done_, *conns_, *resumable_;
    QProgressBar* overall_;
    QWidget* details_;
    SegmentBar* bar_;
    ConnectionList* table_;
    ConnColors colors_;
    QGroupBox* extractBox_;
    QProgressBar* extractBar_;
    ElidedLabel *extractFile_, *extractDest_;
    QLabel *extractFiles_, *extractThreads_, *extractSpeed_;
    QPushButton *toggle_, *detailsBtn_, *openFolder_;
};

}  // namespace fdl

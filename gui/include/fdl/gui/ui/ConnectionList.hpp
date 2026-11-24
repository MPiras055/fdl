#pragma once
// What the connections of a download are doing, drawn in the colour each one keeps while it
// lives: the same colour marks it in the file map (SegmentBar) and in the list below it.
#include <QColor>
#include <QWidget>

#include <utility>
#include <vector>

#include "fdl/model/Download.hpp"

namespace fdl {

// Gives every live connection a colour of the spectrum and keeps it until the connection
// ends (segments are identified by their start, which never changes while they live), so
// colours don't jump when other connections come and go.
class ConnColors {
public:
    void update(const DownloadInfo& i);
    // The connection's colour, or an invalid colour when `start` isn't a live connection.
    QColor color(std::int64_t start) const;
    int index(std::int64_t start) const;  // 0.. in the order connections appeared; -1 if not live

private:
    std::vector<std::pair<std::int64_t, int>> live_;  // segment start -> number
    int next_ = 0;
};

// One line per live connection: number in its colour, the byte range it fetches, how far it
// is, its speed.
class ConnectionList : public QWidget {
    Q_OBJECT
public:
    static constexpr int kRowHeight = 26;
    static constexpr std::size_t kMaxRows = 64;  // a download has at most 32 connections
    explicit ConnectionList(QWidget* parent = nullptr) : QWidget(parent) {
        QSizePolicy sp(QSizePolicy::Expanding, QSizePolicy::Preferred);
        sp.setHeightForWidth(true);
        setSizePolicy(sp);
    }
    void setInfo(const DownloadInfo& i, const ConnColors& colors);
    QSize sizeHint() const override;
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override;
    QSize minimumSizeHint() const override { return {240, kRowHeight}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    struct Line {
        int number;
        QColor color;
        std::int64_t from, to, done, length;
        double speed;
        int retries;
        bool active;
    };
    std::vector<Line> lines_;
    int more_ = 0;
    int columnsFor(int width) const;  // wide windows list connections side by side
    bool idle_ = true;
};

}  // namespace fdl

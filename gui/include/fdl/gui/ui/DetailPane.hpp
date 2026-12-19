#pragma once
// The strip under the list for the selected download: its connections (with the file map),
// its speed over time, and the facts about it.
#include <QWidget>

#include "fdl/gui/ui/ConnectionList.hpp"
#include "fdl/service/Row.hpp"

class QLabel;
class QToolButton;
class QTabWidget;
class QTimer;

namespace fdl {

class ElidedLabel;
class SegmentBar;
class SpeedGraph;

class DetailPane : public QWidget {
    Q_OBJECT
public:
    explicit DetailPane(QWidget* parent = nullptr);
    // The download shown (nullptr: none). Cheap to call on every row update.
    void setRow(const Row* row);
    DownloadId id() const { return id_; }
    int desiredHeight(int width) const;

signals:
    void expandToggled(bool expanded);
    void wantsHeight(int height);  // the connections need more room than the panel has (the window may grow it)  // the panel's own button: taller (true) or back to normal

private:
    void refresh();
    void tickSecond();

    DownloadId id_ = 0;
    DownloadId shownId_ = 0;
    int askedHeight_ = 0;
    Row row_;
    bool dirty_ = false;
    bool graphReset_ = false;
    QTabWidget* tabs_;
    ElidedLabel* title_;
    QToolButton* expand_;
    bool expanded_ = false;
    int userTab_ = 0;
    QLabel* badge_;
    SegmentBar* map_;
    ConnectionList* conns_;
    SpeedGraph* graph_;
    ConnColors colors_;
    ElidedLabel *address_, *status_, *saved_, *size_, *category_, *resume_, *connections_, *added_, *network_;
    QTimer* timer_;
};

}  // namespace fdl

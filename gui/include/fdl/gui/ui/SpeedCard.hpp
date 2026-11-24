#pragma once
#include <QWidget>

#include <deque>

namespace fdl {

// The total transfer rate of everything running: the number, how many downloads are active,
// a minute of history as a filled sparkline, and the peak.
class SpeedCard : public QWidget {
    Q_OBJECT
public:
    explicit SpeedCard(QWidget* parent = nullptr) : QWidget(parent) { setMinimumHeight(118); }
    // Call once a second.
    void push(double bytesPerSecond, int active);
    QSize sizeHint() const override { return {200, 118}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    static constexpr std::size_t kSamples = 60;
    std::deque<double> samples_;
    double peak_ = 0;
    int active_ = 0;
};

}  // namespace fdl

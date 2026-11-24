#include "fdl/gui/dialogs/ProgressDialog.hpp"

#include <QDesktopServices>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QScreen>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "fdl/gui/app/DownloadModel.hpp"
#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/ui/ElidedLabel.hpp"
#include "fdl/gui/ui/Theme.hpp"

namespace fdl {

namespace {
QLabel* addRow(QFormLayout* form, const QString& name) {
    auto* l = new QLabel;
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(name, l);
    return l;
}
ElidedLabel* addElidedRow(QFormLayout* form, const QString& name) {
    auto* l = new ElidedLabel;
    form->addRow(name, l);
    return l;
}
}  // namespace

// ---- SegmentBar ---------------------------------------------------------------------

void SegmentBar::setInfo(std::int64_t size, const std::vector<Segment>& segs, const std::vector<ConnInfo>& conns,
                         const ConnColors& colors) {
    size_ = size;
    segs_ = segs;
    conns_ = conns;
    colors_.resize(segs.size());
    for (std::size_t k = 0; k < segs.size(); ++k) colors_[k] = colors.color(segs[k].start);
    update();
}

void SegmentBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Tokens& t = tokens();
    QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(r, 5, 5);
    p.setClipPath(clip);
    p.fillRect(r, t.alt);
    const QColor finished = withAlpha(t.accent, 0.6);
    if (size_ > 0) {
        double scale = r.width() / double(size_);
        for (std::size_t k = 0; k < segs_.size(); ++k) {
            const auto& s = segs_[k];
            double x = r.left() + double(s.start) * scale;
            double w = double(s.downloaded) * scale;
            const bool live = k < conns_.size() && conns_[k].active;
            const QColor col = k < colors_.size() && colors_[k].isValid() ? colors_[k] : t.accent;
            if (s.downloaded > 0)
                p.fillRect(QRectF(x, r.top(), std::max(w, 1.0), r.height()), live ? col : finished);
            if (live) {  // write head of a live connection, in its colour
                p.setPen(QPen(withAlpha(col, 0.4), 6));
                p.drawLine(QPointF(x + w, r.top() + 2), QPointF(x + w, r.bottom() - 2));
                p.setPen(QPen(col.lighter(130), 2));
                p.drawLine(QPointF(x + w, r.top() + 2), QPointF(x + w, r.bottom() - 2));
            }
        }
    }
    p.setClipping(false);
    p.setPen(t.border);
    p.drawRoundedRect(r, 5, 5);
}

// ---- SpeedGraph ---------------------------------------------------------------------

void SpeedGraph::push(double v) {
    samples_.push_back(std::max(v, 0.0));
    if (samples_.size() > kSeconds) samples_.pop_front();
    peak_ = std::max(peak_, samples_.back());
    update();
}

double SpeedGraph::average(std::size_t seconds) const {
    if (samples_.empty()) return 0;
    std::size_t n = std::min(seconds, samples_.size());
    double sum = 0;
    for (std::size_t k = samples_.size() - n; k < samples_.size(); ++k) sum += samples_[k];
    return sum / double(n);
}

void SpeedGraph::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(r, 8, 8);
    p.setClipPath(clip);
    p.fillRect(r, tokens().base);

    // Scale to the recent peak (not the all-time one), with headroom for the labels.
    double top = 0;
    for (double v : samples_) top = std::max(top, v);
    top = std::max(top * 1.35, 1.0);
    QColor bar = tokens().dark ? tokens().accent.lighter(120) : tokens().accent;
    QColor grid = tokens().border;
    grid.setAlpha(140);
    p.setPen(grid);
    for (int k = 1; k < 4; ++k) p.drawLine(QPointF(r.left(), r.top() + r.height() * k / 4), QPointF(r.right(), r.top() + r.height() * k / 4));

    const double slot = r.width() / double(kSeconds);
    const double w = std::max(slot - 1.0, 1.0);
    const double off = double(kSeconds - samples_.size()) * slot;  // newest sample at the right edge
    for (std::size_t k = 0; k < samples_.size(); ++k) {
        double h = samples_[k] / top * (r.height() - 2);
        if (h < 0.5) continue;
        QColor c = bar;
        c.setAlpha(k + 1 == samples_.size() ? 255 : 190);
        p.fillRect(QRectF(r.left() + off + double(k) * slot, r.bottom() - h, w, h), c);
    }

    p.setClipping(false);
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.9);
    p.setFont(f);
    double cur = samples_.empty() ? 0 : samples_.back();
    auto label = [&](double v) { return v > 0 ? humanSpeed(v) : QStringLiteral("0 B/s"); };
    p.setPen(tokens().text);
    p.drawText(r.adjusted(10, 6, -10, 0), Qt::AlignLeft | Qt::AlignTop,
               tr("Current  %1     Average  %2     Peak  %3").arg(label(cur), label(average(kSeconds)), label(peak_)));
    p.setPen(tokens().border);
    p.drawRoundedRect(r, 8, 8);
}

// ---- ProgressDialog -----------------------------------------------------------------

QLabel* ProgressDialog::makeStat(QGridLayout* grid, int column, const QString& caption) {
    auto* box = new QWidget;
    box->setProperty("card", true);
    auto* l = new QVBoxLayout(box);
    l->setContentsMargins(12, 8, 12, 8);
    l->setSpacing(2);
    auto* cap = new QLabel(caption);
    cap->setProperty("muted", true);
    auto* value = new QLabel(QStringLiteral("–"));
    value->setProperty("statValue", true);
    l->addWidget(cap);
    l->addWidget(value);
    grid->addWidget(box, 0, column);
    return value;
}

ProgressDialog::ProgressDialog(DownloadId id, QWidget* parent) : QDialog(parent), id_(id) {
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumWidth(560);
    resize(640, 360);

    title_ = new ElidedLabel;
    title_->setProperty("heading", true);
    status_ = new ElidedLabel(Qt::ElideRight);
    status_->setProperty("muted", true);

    overall_ = new QProgressBar;
    overall_->setRange(0, 1000);
    overall_->setMinimumHeight(22);

    auto* stats = new QGridLayout;
    stats->setSpacing(8);
    speed_ = makeStat(stats, 0, tr("Speed"));
    eta_ = makeStat(stats, 1, tr("Time left"));
    done_ = makeStat(stats, 2, tr("Downloaded"));
    conns_ = makeStat(stats, 3, tr("Connections"));
    conns_->parentWidget()->setToolTip(tr("active / allowed by the adaptive controller / maximum"));

    graph_ = new SpeedGraph;

    // Details: file map + the connections that are receiving right now.
    details_ = new QWidget;
    auto* dform = new QFormLayout;
    dform->setContentsMargins(0, 0, 0, 0);
    url_ = addElidedRow(dform, tr("URL"));
    resumable_ = addRow(dform, tr("Resumable"));
    bar_ = new SegmentBar;
    table_ = new ConnectionList;
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(table_);
    scroll->setMinimumHeight(220);
    scroll->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));
    auto* dl = new QVBoxLayout(details_);
    dl->setContentsMargins(0, 4, 0, 0);
    dl->addLayout(dform);
    dl->addWidget(bar_);
    dl->addWidget(scroll, 1);
    details_->hide();

    // Extraction phase.
    extractBox_ = new QGroupBox(tr("Extraction"));
    auto* xf = new QFormLayout(extractBox_);
    extractBar_ = new QProgressBar;
    extractBar_->setRange(0, 1000);
    xf->addRow(extractBar_);
    extractFile_ = addElidedRow(xf, tr("Current file:"));
    extractFiles_ = addRow(xf, tr("Files:"));
    extractThreads_ = addRow(xf, tr("Threads:"));
    extractSpeed_ = addRow(xf, tr("Speed:"));
    extractDest_ = addElidedRow(xf, tr("Destination:"));
    extractBox_->hide();

    detailsBtn_ = new QPushButton(tr("Details ▾"));
    detailsBtn_->setFlat(true);
    openFolder_ = new QPushButton(tr("Open folder"));
    toggle_ = new QPushButton(tr("Pause"));
    toggle_->setProperty("primary", true);
    auto* close = new QPushButton(tr("Close"));
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(detailsBtn_);
    buttons->addStretch(1);
    buttons->addWidget(openFolder_);
    buttons->addWidget(close);
    buttons->addWidget(toggle_);

    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(toggle_, &QPushButton::clicked, this, [this] {
        if (state_ == State::Paused || state_ == State::Failed) emit resumeRequested(id_);
        else emit pauseRequested(id_);
    });
    connect(detailsBtn_, &QPushButton::clicked, this, [this] {
        bool show = !details_->isVisible();
        details_->setVisible(show);
        detailsBtn_->setText(show ? tr("Details ▴") : tr("Details ▾"));
        if (show) refresh();
        QTimer::singleShot(0, this, [this, show] {
            const int room = screen() ? screen()->availableSize().height() - 80 : 700;  // never taller than the screen
            if (show) resize(width(), std::min(std::max(height(), 660), std::max(room, 300)));
            else resize(width(), minimumSizeHint().height());
        });
    });
    connect(openFolder_, &QPushButton::clicked, this, [this] {
        QString dir = !last_.extract.destDir.empty() && last_.state == State::Completed
                          ? QString::fromStdString(last_.extract.destDir)
                          : QFileInfo(QString::fromStdString(last_.path)).absolutePath();
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(20, 18, 20, 16);
    lay->setSpacing(10);
    lay->addWidget(title_);
    lay->addWidget(status_);
    lay->addWidget(overall_);
    lay->addLayout(stats);
    lay->addWidget(graph_);
    lay->addWidget(details_, 1);
    lay->addWidget(extractBox_);
    lay->addStretch(0);
    lay->addLayout(buttons);

    timer_ = new QTimer(this);
    timer_->setInterval(250);
    connect(timer_, &QTimer::timeout, this, [this] {
        if (dirty_ && isVisible() && !isMinimized()) refresh();
    });
    timer_->start();

    // The numbers people read (rate, time left) change once a second, from a few seconds'
    // average, instead of flickering with every 4 Hz report; the graph gets a bar per second.
    second_ = new QTimer(this);
    second_->setInterval(1000);
    connect(second_, &QTimer::timeout, this, &ProgressDialog::tickSecond);
    second_->start();
}

void ProgressDialog::tickSecond() {
    graph_->push(last_.state == State::Downloading ? last_.speed : 0);
    if (isVisible()) refresh();
}

void ProgressDialog::showEvent(QShowEvent* e) {
    QDialog::showEvent(e);
    refresh();
}

void ProgressDialog::update(const DownloadInfo& i) {
    if (i.state == State::Extracting && last_.state != State::Extracting && details_->isVisible())
        detailsBtn_->click();  // all segments are done: make room for the extraction view
    last_ = i;  // the whole snapshot, copied once; painting happens on the timer
    if (i.state != state_) lastStats_ = {};  // a state change shows at once
    state_ = i.state;
    dirty_ = true;
}

void ProgressDialog::refresh() {
    dirty_ = false;
    const DownloadInfo& i = last_;
    double frac = i.size > 0 ? double(i.downloaded) / double(i.size) : (i.state == State::Completed ? 1 : 0);
    QString name = QString::fromStdString(i.fileName);
    setWindowTitle(i.state == State::Extracting ? tr("Extracting %1").arg(name)
                                                : QStringLiteral("%1%  %2").arg(frac * 100, 0, 'f', 0).arg(name));
    title_->setText(name.isEmpty() ? QString::fromStdString(i.url) : name);
    QString status = i.state == State::Failed ? stateText(i.state) + ": " + QString::fromStdString(i.error) : stateText(i.state);
    if (!i.note.empty() && i.state != State::Failed) status += QStringLiteral(" — ") + QString::fromStdString(i.note);
    status_->setText(status);
    const auto now = std::chrono::steady_clock::now();
    if (now - lastStats_ >= std::chrono::milliseconds(900)) {
        lastStats_ = now;
        double smooth = graph_->average(5);  // last 5 s: steady enough to read
        if (smooth <= 0) smooth = i.speed;
        bool live = i.state == State::Downloading && smooth > 0;
        speed_->setText(live ? humanSpeed(smooth) : QStringLiteral("–"));
        QString eta = live && i.size > 0 ? humanDuration(double(i.size - i.downloaded) / smooth) : QString();
        eta_->setText(eta.isEmpty() ? QStringLiteral("–") : eta);
    }
    done_->setText(i.size > 0 ? QStringLiteral("%1 / %2").arg(humanSize(double(i.downloaded)), humanSize(double(i.size)))
                              : humanSize(double(i.downloaded)));
    conns_->setText(i.maxConnections > 0
                        ? QStringLiteral("%1 / %2").arg(i.activeConnections).arg(i.targetConnections)
                        : QStringLiteral("–"));
    overall_->setValue(int(frac * 1000));
    overall_->setFormat(QStringLiteral("%1%").arg(frac * 100, 0, 'f', 1));
    toggle_->setText(i.state == State::Paused || i.state == State::Failed ? tr("Resume") : tr("Pause"));
    toggle_->setEnabled(i.state != State::Completed && i.state != State::Extracting);
    openFolder_->setEnabled(!i.path.empty());
    if (details_->isVisible()) {
        url_->setText(QString::fromStdString(i.url));
        resumable_->setText(i.state == State::Probing ? QString() : i.resumable ? tr("Yes") : tr("No"));
        colors_.update(i);
        bar_->setInfo(i.size, i.segments, i.conns, colors_);
        table_->setInfo(i, colors_);
    }
    refreshExtraction(i);
}

void ProgressDialog::refreshExtraction(const DownloadInfo& i) {
    const auto& x = i.extract;
    extractBox_->setVisible(x.active);
    if (!x.active) return;
    bool archive = x.phase.empty();  // else ffmpeg merge/convert: no files/threads/bytes
    extractBox_->setTitle(archive ? tr("Extraction") : QString::fromStdString(x.phase));
    auto* xf = static_cast<QFormLayout*>(extractBox_->layout());
    for (QWidget* w : {static_cast<QWidget*>(extractFiles_), static_cast<QWidget*>(extractThreads_),
                       static_cast<QWidget*>(extractSpeed_)})
        xf->setRowVisible(w, archive);
    double frac = x.total > 0 ? double(x.done) / double(x.total) : 0;
    extractBar_->setValue(int(frac * 1000));
    extractBar_->setFormat(QStringLiteral("%1%").arg(frac * 100, 0, 'f', 1));
    QString file = QString::fromStdString(x.current);
    if (i.state == State::Completed)
        file = x.error.empty() ? tr("Done") : tr("Failed: %1").arg(QString::fromStdString(x.error));
    extractFile_->setText(file);
    extractFiles_->setText(x.filesTotal > 0 ? QStringLiteral("%1 / %2").arg(x.filesDone).arg(x.filesTotal)
                                            : QString::number(x.filesDone));
    extractThreads_->setText(x.threads > 1 ? tr("%1 in parallel").arg(x.threads) : QStringLiteral("1"));
    extractSpeed_->setText(i.state == State::Extracting ? humanSpeed(x.speed) : QString());
    extractDest_->setText(QString::fromStdString(x.destDir));
}

}  // namespace fdl

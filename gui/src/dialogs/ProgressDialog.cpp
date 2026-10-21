#include "fdl/gui/dialogs/ProgressDialog.hpp"

#include <QCheckBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "fdl/gui/app/DownloadModel.hpp"
#include "fdl/gui/app/Format.hpp"

namespace fdl {

namespace {
enum Col { ColIndex, ColProgress, ColDone, ColSize, ColSpeed, ColStatus, ColCount };

QLabel* addRow(QFormLayout* form, const QString& name) {
    auto* l = new QLabel;
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(name, l);
    return l;
}
}  // namespace

// ---- SegmentBar ---------------------------------------------------------------------

void SegmentBar::setInfo(std::int64_t size, std::vector<Segment> segs, std::vector<ConnInfo> conns) {
    size_ = size;
    segs_ = std::move(segs);
    conns_ = std::move(conns);
    update();
}

void SegmentBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    QRectF r = rect().adjusted(0, 0, -1, -1);
    p.fillRect(r, palette().base());
    QColor receiving = palette().highlight().color();
    QColor finished = receiving.darker(135);
    if (size_ > 0) {
        double scale = r.width() / double(size_);
        for (std::size_t k = 0; k < segs_.size(); ++k) {
            const auto& s = segs_[k];
            double x = r.left() + double(s.start) * scale;
            double w = double(s.downloaded) * scale;
            if (s.downloaded > 0)
                p.fillRect(QRectF(x, r.top(), std::max(w, 1.0), r.height()), s.complete() ? finished : receiving);
            p.setPen(palette().mid().color());
            p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
            if (k < conns_.size() && conns_[k].active) {  // write head of a live connection
                p.setPen(QPen(palette().text().color(), 2));
                p.drawLine(QPointF(x + w, r.top() + 2), QPointF(x + w, r.bottom() - 2));
            }
        }
    }
    p.setPen(palette().mid().color());
    p.drawRect(r);
}

// ---- ProgressDialog -----------------------------------------------------------------

ProgressDialog::ProgressDialog(DownloadId id, QWidget* parent) : QDialog(parent), id_(id) {
    setAttribute(Qt::WA_DeleteOnClose);
    resize(720, 620);

    auto* form = new QFormLayout;
    url_ = addRow(form, tr("URL:"));
    url_->setWordWrap(true);
    status_ = addRow(form, tr("Status:"));
    size_ = addRow(form, tr("File size:"));
    done_ = addRow(form, tr("Downloaded:"));
    speed_ = addRow(form, tr("Transfer rate:"));
    eta_ = addRow(form, tr("Time left:"));
    resumable_ = addRow(form, tr("Resume capability:"));
    connections_ = addRow(form, tr("Connections:"));
    connections_->setToolTip(tr("active / allowed by the adaptive controller / maximum"));

    overall_ = new QProgressBar;
    overall_->setRange(0, 1000);

    // Details: file map + one row per segment/connection.
    details_ = new QWidget;
    auto* dl = new QVBoxLayout(details_);
    dl->setContentsMargins(0, 0, 0, 0);
    dl->addWidget(new QLabel(tr("File map (each segment; markers are live connections):")));
    bar_ = new SegmentBar;
    dl->addWidget(bar_);
    table_ = new QTableWidget(0, ColCount);
    table_->setHorizontalHeaderLabels({tr("#"), tr("Progress"), tr("Downloaded"), tr("Size"), tr("Speed"), tr("Status")});
    table_->setItemDelegateForColumn(ColProgress, new ProgressDelegate(table_));
    auto* hh = table_->horizontalHeader();
    hh->setSectionResizeMode(QHeaderView::ResizeToContents);
    hh->setSectionResizeMode(ColProgress, QHeaderView::Stretch);
    table_->verticalHeader()->hide();
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setShowGrid(false);
    dl->addWidget(table_, 1);
    showFinished_ = new QCheckBox(tr("Show finished segments"));
    connect(showFinished_, &QCheckBox::toggled, this, [this] { updateConnections(last_); });
    dl->addWidget(showFinished_);

    // Extraction phase.
    extractBox_ = new QGroupBox(tr("Extraction"));
    auto* xf = new QFormLayout(extractBox_);
    extractBar_ = new QProgressBar;
    extractBar_->setRange(0, 1000);
    xf->addRow(extractBar_);
    extractFile_ = addRow(xf, tr("Current file:"));
    extractFiles_ = addRow(xf, tr("Files:"));
    extractThreads_ = addRow(xf, tr("Threads:"));
    extractSpeed_ = addRow(xf, tr("Speed:"));
    extractDest_ = addRow(xf, tr("Destination:"));
    extractDest_->setWordWrap(true);
    extractBox_->hide();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    detailsBtn_ = buttons->addButton(tr("Hide details <<"), QDialogButtonBox::ActionRole);
    openFolder_ = buttons->addButton(tr("Open folder"), QDialogButtonBox::ActionRole);
    toggle_ = buttons->addButton(tr("Pause"), QDialogButtonBox::ActionRole);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    connect(toggle_, &QPushButton::clicked, this, [this] {
        if (state_ == State::Paused || state_ == State::Failed) emit resumeRequested(id_);
        else emit pauseRequested(id_);
    });
    connect(detailsBtn_, &QPushButton::clicked, this, [this] {
        bool show = !details_->isVisible();
        details_->setVisible(show);
        detailsBtn_->setText(show ? tr("Hide details <<") : tr("Show details >>"));
        int w = width();
        adjustSize();  // shrink/grow vertically only
        resize(std::max(w, width()), show ? std::max(height(), 560) : height());
    });
    connect(openFolder_, &QPushButton::clicked, this, [this] {
        QString dir = !last_.extract.destDir.empty() && last_.state == State::Completed
                          ? QString::fromStdString(last_.extract.destDir)
                          : QFileInfo(QString::fromStdString(last_.path)).absolutePath();
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });

    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(overall_);
    lay->addWidget(details_, 1);
    lay->addWidget(extractBox_);
    lay->addWidget(buttons);
}

void ProgressDialog::update(const DownloadInfo& i) {
    if (i.state == State::Extracting && last_.state != State::Extracting && details_->isVisible())
        detailsBtn_->click();  // all segments are done: make room for the extraction view
    last_ = i;
    state_ = i.state;
    double frac = i.size > 0 ? double(i.downloaded) / double(i.size) : (i.state == State::Completed ? 1 : 0);
    if (i.state == State::Extracting)
        setWindowTitle(tr("Extracting %1").arg(QString::fromStdString(i.fileName)));
    else
        setWindowTitle(QStringLiteral("%1% %2").arg(frac * 100, 0, 'f', 0).arg(QString::fromStdString(i.fileName)));
    url_->setText(QString::fromStdString(i.url));
    QString status = i.state == State::Failed ? stateText(i.state) + ": " + QString::fromStdString(i.error)
                                              : stateText(i.state);
    if (!i.note.empty() && i.state != State::Failed) status += QStringLiteral(" — ") + QString::fromStdString(i.note);
    status_->setText(status);
    size_->setText(humanSize(double(i.size)));
    done_->setText(QStringLiteral("%1 (%2%)").arg(humanSize(double(i.downloaded))).arg(frac * 100, 0, 'f', 1));
    speed_->setText(i.state == State::Downloading ? humanSpeed(i.speed) : QString());
    eta_->setText(i.state == State::Downloading ? humanDuration(i.eta) : QString());
    resumable_->setText(i.state == State::Probing ? QString() : i.resumable ? tr("Yes") : tr("No"));
    connections_->setText(i.maxConnections > 0
                              ? QStringLiteral("%1 / %2 / %3").arg(i.activeConnections).arg(i.targetConnections).arg(i.maxConnections)
                              : QString());
    overall_->setValue(int(frac * 1000));
    overall_->setFormat(QStringLiteral("%1%").arg(frac * 100, 0, 'f', 1));
    toggle_->setText(i.state == State::Paused || i.state == State::Failed ? tr("Resume") : tr("Pause"));
    toggle_->setEnabled(i.state != State::Completed && i.state != State::Extracting);
    openFolder_->setEnabled(!i.path.empty());
    bar_->setInfo(i.size, i.segments, i.conns);
    updateConnections(i);
    updateExtraction(i);
}

void ProgressDialog::updateConnections(const DownloadInfo& i) {
    std::vector<std::size_t> rows;
    for (std::size_t k = 0; k < i.segments.size(); ++k)
        if (showFinished_->isChecked() || !i.segments[k].complete()) rows.push_back(k);
    table_->setRowCount(int(rows.size()));
    for (int r = 0; r < int(rows.size()); ++r) {
        std::size_t k = rows[r];
        const Segment& s = i.segments[k];
        ConnInfo c = k < i.conns.size() ? i.conns[k] : ConnInfo{};
        auto cell = [&](int col) {
            auto* item = table_->item(r, col);
            if (!item) table_->setItem(r, col, item = new QTableWidgetItem);
            return item;
        };
        double frac = s.length() > 0 ? double(s.downloaded) / double(s.length()) : (s.complete() ? 1 : 0);
        cell(ColIndex)->setText(QString::number(k + 1));
        cell(ColProgress)->setText(QStringLiteral("%1%").arg(frac * 100, 0, 'f', 1));
        cell(ColProgress)->setData(DownloadModel::FractionRole, frac);
        cell(ColDone)->setText(humanSize(double(s.downloaded)));
        cell(ColSize)->setText(s.length() >= 0 ? humanSize(double(s.length())) : QStringLiteral("?"));
        cell(ColSpeed)->setText(c.active ? humanSpeed(c.speed) : QString());
        QString st;
        if (s.complete()) st = tr("Finished");
        else if (c.active) st = tr("Receiving data");
        else if (c.retries > 0) st = tr("Retrying (%1)").arg(c.retries);
        else if (i.state == State::Downloading) st = tr("Waiting for a connection slot");
        else st = tr("Idle");
        cell(ColStatus)->setText(st);
    }
}

void ProgressDialog::updateExtraction(const DownloadInfo& i) {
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

#include "fdl/gui/ui/DetailPane.hpp"

#include <QDateTime>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "fdl/gui/app/DownloadModel.hpp"
#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/dialogs/ProgressDialog.hpp"
#include "fdl/gui/ui/ElidedLabel.hpp"
#include "fdl/gui/ui/Icons.hpp"
#include <QToolButton>

namespace fdl {

namespace {
ElidedLabel* value(QGridLayout* g, int row, int col, const QString& name, Qt::TextElideMode mode = Qt::ElideMiddle) {
    auto* cap = new QLabel(name);
    cap->setProperty("muted", true);
    auto* v = new ElidedLabel(mode);
    g->addWidget(cap, row, col * 2, Qt::AlignTop);
    g->addWidget(v, row, col * 2 + 1);
    return v;
}
}  // namespace

DetailPane::DetailPane(QWidget* parent) : QWidget(parent) {
    tabs_ = new QTabWidget;
    tabs_->setObjectName(QStringLiteral("detailTabs"));
    tabs_->setDocumentMode(true);

    // Connections: the file map above the per-connection lines.
    auto* connPage = new QWidget;
    auto* cl = new QVBoxLayout(connPage);
    cl->setContentsMargins(14, 8, 14, 8);
    cl->setSpacing(8);
    map_ = new SegmentBar;
    conns_ = new ConnectionList;
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(conns_);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));
    cl->addWidget(map_);
    cl->addWidget(scroll, 1);
    tabs_->addTab(connPage, tr("Connections"));

    // Speed of this download over the last 90 s.
    auto* speedPage = new QWidget;
    auto* sl = new QVBoxLayout(speedPage);
    sl->setContentsMargins(14, 8, 14, 10);
    graph_ = new SpeedGraph;
    sl->addWidget(graph_);
    tabs_->addTab(speedPage, tr("Speed"));

    // Info.
    auto* infoPage = new QWidget;
    auto* g = new QGridLayout(infoPage);
    g->setContentsMargins(14, 10, 14, 10);
    g->setHorizontalSpacing(14);
    g->setVerticalSpacing(6);
    g->setColumnStretch(1, 3);
    g->setColumnStretch(3, 2);
    address_ = value(g, 0, 0, tr("Address"));
    status_ = value(g, 1, 0, tr("Status"), Qt::ElideRight);
    saved_ = value(g, 2, 0, tr("Saved to"));
    size_ = value(g, 0, 1, tr("Size"));
    category_ = value(g, 1, 1, tr("Category"));
    resume_ = value(g, 2, 1, tr("Resume"));
    connections_ = value(g, 3, 1, tr("Connections"));
    added_ = value(g, 3, 0, tr("Added"));
    network_ = value(g, 4, 0, tr("Network"), Qt::ElideRight);
    g->setRowStretch(5, 1);
    tabs_->addTab(infoPage, tr("Info"));

    // The name of the download in the tab bar's corner.
    auto* corner = new QWidget;
    auto* ch = new QHBoxLayout(corner);
    ch->setContentsMargins(0, 0, 14, 0);
    ch->setSpacing(8);
    title_ = new ElidedLabel;
    title_->setProperty("muted", true);
    title_->setMaximumWidth(320);
    expand_ = new QToolButton;
    expand_->setObjectName(QStringLiteral("tool"));
    expand_->setIcon(icon(Icon::ChevronUp));
    expand_->setIconSize(QSize(16, 16));
    expand_->setToolTip(tr("Make this panel taller or shorter"));
    connect(expand_, &QToolButton::clicked, this, [this] {
        expanded_ = !expanded_;
        expand_->setIcon(icon(expanded_ ? Icon::ChevronDown : Icon::ChevronUp));
        emit expandToggled(expanded_);
    });
    badge_ = new QLabel;
    badge_->setProperty("pill", true);
    ch->addWidget(title_);
    ch->addWidget(badge_);
    ch->addWidget(expand_);
    tabs_->setCornerWidget(corner, Qt::TopRightCorner);
    connect(tabs_->tabBar(), &QTabBar::tabBarClicked, this, [this](int k) {
        userTab_ = k;  // what the user picks by hand is what a running download opens on
        dirty_ = true;
    });

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->addWidget(tabs_);

    // The numbers refresh at most 4 times a second (and not while hidden); the graph gets a
    // sample a second.
    timer_ = new QTimer(this);
    timer_->setInterval(250);
    connect(timer_, &QTimer::timeout, this, [this] {
        if (dirty_ && isVisible()) refresh();
    });
    timer_->start();
    auto* second = new QTimer(this);
    second->setInterval(1000);
    connect(second, &QTimer::timeout, this, &DetailPane::tickSecond);
    second->start();
}

void DetailPane::setRow(const Row* row) {
    if (!row) {
        id_ = 0;
        shownId_ = 0;
        hide();
        return;
    }
    if (row->rec.id != id_) {  // a different download: its own history
        id_ = row->rec.id;
        colors_ = ConnColors{};
        graphReset_ = true;
        askedHeight_ = 0;
        // Connections only mean something while it runs: a finished or stopped download opens on Info.
        const State st = row->info.state;
        const bool running = st == State::Probing || st == State::Downloading || st == State::Extracting;
        tabs_->setCurrentIndex(running ? userTab_ : (userTab_ == 0 ? 2 : userTab_));
    }
    const bool changed = row->rec.id != shownId_;
    shownId_ = row->rec.id;
    row_ = *row;
    dirty_ = true;
    if (isHidden()) show();
    if (changed) refresh();  // the new download's numbers now, not on the next timer tick
}

void DetailPane::tickSecond() {
    if (!id_) return;
    if (graphReset_) {
        graphReset_ = false;
        graph_->reset();
    }
    graph_->push(row_.info.state == State::Downloading ? row_.info.speed : 0);
}

void DetailPane::refresh() {
    dirty_ = false;
    const DownloadInfo& i = row_.info;
    const DownloadRecord& r = row_.rec;
    colors_.update(i);
    title_->setText(QString::fromStdString(i.fileName));
    badge_->setText(tr("%1 conn").arg(i.activeConnections));
    if (tabs_->currentIndex() == 0) {
        map_->setInfo(i.size, i.segments, i.conns, colors_);
        conns_->setInfo(i, colors_);
        // The details arrive after the selection: ask for room once the lines are known.
        const int want = desiredHeight(width());
        if (want > askedHeight_ + ConnectionList::kRowHeight / 2) {
            askedHeight_ = want;
            emit wantsHeight(want);
        }
    }
    address_->setText(QString::fromStdString(i.url));
    status_->setText(i.state == State::Failed ? QString::fromStdString(i.error) : detailText(row_));
    saved_->setText(QString::fromStdString(r.path.empty() ? r.request.dir : r.path));
    size_->setText(i.size > 0 ? tr("%1 of %2").arg(humanSize(double(i.downloaded)), humanSize(double(i.size))) : humanSize(double(i.downloaded)));
    category_->setText(QString::fromStdString(r.category));
    resume_->setText(i.state == State::Probing ? QString() : i.resumable ? tr("Supported") : tr("Not supported"));
    const bool live = i.state == State::Downloading || i.state == State::Probing;
    connections_->setText(live && i.maxConnections > 0 ? QStringLiteral("%1 / %2").arg(i.activeConnections).arg(i.maxConnections)
                                                       : QStringLiteral("–"));
    badge_->setVisible(live && i.maxConnections > 1);
    // Where the time goes: how many requests, the server's delay before the first byte, and what was received but not kept.
    if (i.requests > 0) {
        QString net = tr("%1 requests").arg(i.requests);
        if (i.avgWaitMs > 0) net += tr(" · %1 ms wait each").arg(i.avgWaitMs, 0, 'f', 0);
        net += tr(" · %1 connections").arg(i.newConnections);
        if (i.failedRequests > 0) net += tr(" · %1 failed").arg(i.failedRequests);
        const double lost = double(i.wireBytes) - double(i.downloaded);
        if (i.wireBytes > 0 && lost > 0.005 * double(i.wireBytes))
            net += tr(" · %1 discarded (%2%)").arg(humanSize(lost)).arg(100.0 * lost / double(i.wireBytes), 0, 'f', 1);
        network_->setText(net);
    } else {
        network_->setText(QStringLiteral("–"));
    }
    added_->setText(r.addedAt > 0 ? QDateTime::fromSecsSinceEpoch(r.addedAt).toString(QStringLiteral("d MMM yyyy, hh:mm")) : QString());
}

}  // namespace fdl

namespace fdl {

// How tall the panel wants to be to show every connection of the download (tab bar, file
// map and margins, plus the lines): the window gives it that, up to a limit.
int DetailPane::desiredHeight(int width) const {
    return 118 + conns_->heightForWidth(std::max(200, width - 28));
}

}  // namespace fdl

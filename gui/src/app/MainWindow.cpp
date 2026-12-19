#include "fdl/gui/app/MainWindow.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <cstdio>
#include <QEventLoop>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QPainter>
#include <QMessageBox>
#include <QScreen>
#include <QSettings>
#include <QSignalBlocker>
#include <QProcess>
#include <QStandardPaths>
#include <QSpinBox>
#include <QWindow>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStackedLayout>
#include <QStatusBar>
#include <QStorageInfo>
#include <QStyledItemDelegate>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>

#include <nlohmann/json.hpp>

#include "fdl/gui/app/Client.hpp"
#include "fdl/gui/dialogs/AddDownloadDialog.hpp"
#include "fdl/gui/app/ClipboardWatcher.hpp"
#include "fdl/gui/app/DownloadModel.hpp"
#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/dialogs/ProgressDialog.hpp"
#include "fdl/gui/dialogs/SettingsDialog.hpp"
#include "fdl/gui/dialogs/CleanupDialog.hpp"
#include "fdl/gui/dialogs/MediaDownloadDialog.hpp"
#include "fdl/gui/dialogs/PlaylistDialog.hpp"
#include "fdl/gui/ui/DetailPane.hpp"
#include "fdl/gui/ui/Icons.hpp"
#include "fdl/gui/ui/SpeedCard.hpp"
#include "fdl/gui/ui/Theme.hpp"
#include "fdl/net/Url.hpp"
#include "fdl/service/Protocol.hpp"

namespace fdl {

// Filters the table by the sidebar's category, the state chips and the search text.
class CategoryFilter : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    enum Kind { All, Category };
    enum StateGroup { AnyState, Active, Waiting, Completed, Failed };

    static StateGroup groupOf(State s) {
        switch (s) {
        case State::Probing: case State::Downloading: case State::Extracting: return Active;
        case State::Queued: case State::Paused: return Waiting;
        case State::Completed: return Completed;
        case State::Failed: return Failed;
        }
        return AnyState;
    }

    void set(Kind k, const QString& cat = {}) {
        change([&] {
            kind_ = k;
            cat_ = cat;
        });
    }
    void setGroup(StateGroup g) {
        change([&] { group_ = g; });
    }
    void setText(const QString& t) {
        change([&] { text_ = t.trimmed(); });
    }

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
        auto idx = sourceModel()->index(row, 0, parent);
        if (!text_.isEmpty() && !idx.data(Qt::DisplayRole).toString().contains(text_, Qt::CaseInsensitive)) return false;
        if (group_ != AnyState && groupOf(State(idx.data(DownloadModel::StateRole).toInt())) != group_) return false;
        if (kind_ == Category) return idx.data(DownloadModel::CategoryRole).toString() == cat_;
        return true;
    }
    bool lessThan(const QModelIndex& a, const QModelIndex& b) const override {
        auto* m = static_cast<DownloadModel*>(sourceModel());
        const Row *ra = m->at(a.row()), *rb = m->at(b.row());
        if (a.column() == DownloadModel::Added && ra->rec.addedAt == rb->rec.addedAt) return ra->rec.id < rb->rec.id;
        switch (a.column()) {
        case DownloadModel::Size: return ra->info.size < rb->info.size;
        case DownloadModel::Progress:
            return a.data(DownloadModel::FractionRole).toDouble() < b.data(DownloadModel::FractionRole).toDouble();
        case DownloadModel::Speed: return ra->info.speed < rb->info.speed;
        case DownloadModel::Eta: return ra->info.eta < rb->info.eta;
        case DownloadModel::Added: return ra->rec.addedAt < rb->rec.addedAt;
        default: return QSortFilterProxyModel::lessThan(a, b);
        }
    }

private:
    template <class F>
    void change(F&& f) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
        f();
        endFilterChange();
#else
        f();
        invalidateFilter();
#endif
    }

    Kind kind_ = All;
    StateGroup group_ = AnyState;
    QString cat_, text_;
};

// The sidebar: entries with their count on the right, and small-caps section labels.
class SidebarDelegate : public QStyledItemDelegate {
public:
    enum { SectionRole = Qt::UserRole + 5, CountRole = Qt::UserRole + 4 };
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
        QSize s = QStyledItemDelegate::sizeHint(opt, idx);
        return {s.width(), idx.data(SectionRole).toBool() ? 32 : 36};
    }
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
        const Tokens& t = tokens();
        if (idx.data(SectionRole).toBool()) {
            QFont f = opt.font;
            f.setPointSizeF(opt.font.pointSizeF() * 0.78);
            f.setBold(true);
            f.setLetterSpacing(QFont::AbsoluteSpacing, 0.9);
            p->save();
            p->setFont(f);
            p->setPen(t.muted);
            p->drawText(opt.rect.adjusted(10, 8, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, idx.data().toString());
            p->restore();
            return;
        }
        QStyledItemDelegate::paint(p, opt, idx);
        if (opt.state & QStyle::State_Selected) {  // the accent bar on the left edge
            p->save();
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(Qt::NoPen);
            p->setBrush(t.accent);
            p->drawRoundedRect(QRectF(opt.rect.left() + 0.5, opt.rect.center().y() - 9, 3, 18), 1.5, 1.5);
            p->restore();
        }
        int n = idx.data(CountRole).toInt();
        if (n <= 0) return;
        p->save();
        QFont f = opt.font;
        f.setPointSizeF(opt.font.pointSizeF() * 0.9);
        p->setFont(f);
        p->setPen(opt.state & QStyle::State_Selected ? (t.dark ? t.accent.lighter(135) : t.accent) : t.muted);
        p->drawText(opt.rect.adjusted(0, 0, -10, 0), Qt::AlignRight | Qt::AlignVCenter, QString::number(n));
        p->restore();
    }
};

namespace {
constexpr int kKindRole = Qt::UserRole + 1;

QStringList toQStringList(const std::vector<std::string>& v) {
    QStringList l;
    for (const auto& s : v) l << QString::fromStdString(s);
    return l;
}
}  // namespace

MainWindow::MainWindow(Client& client, bool helper, QWidget* parent)
    : QMainWindow(parent), client_(client), settings_(client.settings()), helper_(helper) {
    applyTheme(*qobject_cast<QApplication*>(QApplication::instance()), QString::fromStdString(settings_.theme),
               QString::fromStdString(settings_.accent));
    model_ = new DownloadModel(this);
    for (const auto& [id, row] : client.rows()) model_->upsert(row);

    buildUi();
    // Where the window was last (Qt keeps a restored window on a screen that exists).
    // A size the person chose is kept; without one the window opens maximized (showInitial).
    sized_ = restoreGeometry(QSettings(QStringLiteral("fdl"), QStringLiteral("fdl")).value(QStringLiteral("window/geometry")).toByteArray());
    if (!helper_) buildTray();

    clipboard_ = new ClipboardWatcher(this);
    connect(clipboard_, &ClipboardWatcher::urlCopied, this, [this](const QString& url) { client_.addUrl(url); });
    applySettings();

    connect(&client_, &Client::rowChanged, this, &MainWindow::onRow);
    connect(&client_, &Client::rowRemoved, this, [this](DownloadId id) {
        if (auto dlg = progress_.take(id)) dlg->close();
        model_->removeId(id);
        filter_->invalidate();
    });
    connect(&client_, &Client::snapshot, this, [this](const std::vector<Row>& rows, const Settings& s) {
        settings_ = s;
        client_.sendPresence(isVisible());  // a new connection knows nothing yet
        for (const auto& r : rows) model_->upsert(r);
        applySettings();
        rebuildCategoryTree();
        syncSmartUi();
    });
    connect(&client_, &Client::settingsChanged, this, [this](const Settings& s) {
        settings_ = s;
        applySettings();
        rebuildCategoryTree();
        syncSmartUi();
    });
    connect(&client_, &Client::asked, this, &MainWindow::handleAsk);
    connect(&client_, &Client::showRequested, this, [this](DownloadId id) {
        showAndRaise();
        if (id <= 0) return;
        for (int k = 0; k < filter_->rowCount(); ++k)
            if (filter_->index(k, 0).data(DownloadModel::IdRole).toLongLong() == id) {
                view_->setCurrentIndex(filter_->index(k, 0));
                view_->scrollTo(filter_->index(k, 0));
                break;
            }
    });
    connect(&client_, &Client::notice, this, &MainWindow::onNotice);
    connect(&client_, &Client::updateChanged, this, &MainWindow::onUpdate);
    connect(&client_, &Client::byeReceived, this, [this] {
        if (isVisible()) return;  // somebody is looking: the engine will be started again on the next action
        quitting_ = true;
        qApp->quit();
    });
    connect(&client_, &Client::lost, this, [this] {
        engine_->setText(tr("Engine reconnecting…"));
        statusBar()->showMessage(tr("Lost the connection to the download engine - reconnecting…"));
        QTimer::singleShot(1000, this, [this] {
            if (client_.start(false) == Client::Start::Failed) {
                engine_->setText(tr("Engine not running"));
                statusBar()->showMessage(tr("The download engine is not running."));
            } else {
                engine_->setText(tr("Engine ready"));
                statusBar()->clearMessage();
            }
        });
    });

    auto* timer = new QTimer(this);
    int ticks = 0;
    connect(timer, &QTimer::timeout, this, [this, ticks]() mutable {
        updateCounts();
        if (++ticks % 15 == 1) updateDisk();
    });
    timer->start(1000);
    client_.ready();  // questions that arrived while the window was being built
}

MainWindow::~MainWindow() = default;

void MainWindow::buildUi() {
    setWindowTitle(QStringLiteral("fdl"));
    // Fit the screen: 1920x1080 at 150% scaling is only 1280x720 of room.
    {
        const QSize room = screen() ? screen()->availableSize() : QSize(1280, 800);
        resize(std::min(1180, int(room.width() * 0.92)), std::min(740, int(room.height() * 0.9)));
    }

    auto* central = new QWidget;
    auto* root = new QHBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---- sidebar: brand, where to look, the total speed ----
    auto* side = new QWidget;
    side->setObjectName(QStringLiteral("sidebarPane"));
    side->setFixedWidth(236);
    auto* sl = new QVBoxLayout(side);
    sl->setContentsMargins(0, 16, 0, 12);
    sl->setSpacing(6);
    auto* brand = new QWidget;
    auto* bl = new QHBoxLayout(brand);
    bl->setContentsMargins(18, 0, 18, 8);
    bl->setSpacing(10);
    auto* brandName = new QLabel(QStringLiteral("fdl"));
    brandName->setProperty("brand", true);
    bl->addWidget(new BrandMark(28));
    bl->addWidget(brandName);
    bl->addStretch(1);
    tree_ = new QTreeWidget;
    tree_->setObjectName(QStringLiteral("sidebar"));
    tree_->setHeaderHidden(true);
    tree_->setIndentation(0);
    tree_->setIconSize(QSize(18, 18));
    tree_->setRootIsDecorated(false);
    tree_->setFocusPolicy(Qt::NoFocus);
    tree_->setItemDelegate(new SidebarDelegate(tree_));
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* it) {
        if (!it) return;
        filter_->set(CategoryFilter::Kind(it->data(0, kKindRole).toInt()), it->data(0, Qt::UserRole + 2).toString());
        updateEmptyState();
        updateCounts();
    });
    speedCard_ = new SpeedCard;
    auto* cardWrap = new QHBoxLayout;
    cardWrap->setContentsMargins(12, 0, 12, 0);
    cardWrap->addWidget(speedCard_);
    // footer: options, theme
    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(12, 2, 12, 0);
    footer->setSpacing(4);
    auto* options = new QToolButton;
    options->setObjectName(QStringLiteral("footerButton"));
    options->setText(tr("Options"));
    options->setIcon(icon(Icon::Settings));
    options->setIconSize(QSize(18, 18));
    options->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    options->setCursor(Qt::PointingHandCursor);
    options->setPopupMode(QToolButton::InstantPopup);
    auto* optionsMenu = new QMenu(options);
    optionsMenu->addAction(tr("Options…"), this, [this] { openSettings(SettingsDialog::General); });
    optionsMenu->addAction(tr("Scheduler…"), this, [this] { openSettings(SettingsDialog::Scheduler); });
    optionsMenu->addAction(tr("Clean up leftovers…"), this, &MainWindow::cleanUpLeftovers);
    optionsMenu->addAction(tr("Check for updates"), this, [this] {
        updateAsked_ = true;
        statusBar()->showMessage(tr("Looking for a newer version…"), 5000);
        client_.checkForUpdates();
    });
    optionsMenu->addSeparator();
    auto* panel = optionsMenu->addAction(tr("Show the connections and speed panel"));
    panel->setCheckable(true);
    detailEnabled_ = QSettings(QStringLiteral("fdl"), QStringLiteral("fdl")).value(QStringLiteral("ui/detailPanel"), true).toBool();
    panel->setChecked(detailEnabled_);
    connect(panel, &QAction::toggled, this, [this](bool on) {
        detailEnabled_ = on;
        QSettings(QStringLiteral("fdl"), QStringLiteral("fdl")).setValue(QStringLiteral("ui/detailPanel"), on);
        showDetail();
    });
    options->setMenu(optionsMenu);
    themeBtn_ = new QToolButton;
    themeBtn_->setObjectName(QStringLiteral("footerButton"));
    themeBtn_->setIconSize(QSize(18, 18));
    themeBtn_->setCursor(Qt::PointingHandCursor);
    connect(themeBtn_, &QToolButton::clicked, this, [this] {
        settings_.theme = tokens().dark ? "light" : "dark";  // the other one; Options has "follow the system"
        client_.setSettings(settings_, false);
        applySettings();
    });
    footer->addWidget(options, 1);
    footer->addWidget(themeBtn_);
    sl->addWidget(brand);
    sl->addWidget(tree_, 1);
    sl->addLayout(cardWrap);
    sl->addLayout(footer);
    root->addWidget(side);

    // ---- content ----
    auto* content = new QWidget;
    auto* col = new QVBoxLayout(content);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);

    // header: actions on the selection, search, the smart switch, add
    auto* header = new QWidget;
    header->setObjectName(QStringLiteral("header"));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(18, 14, 18, 6);
    hl->setSpacing(6);
    auto tool = [this](Icon ic, const QString& tip, auto fn) {
        auto* b = new QToolButton;
        b->setObjectName(QStringLiteral("tool"));
        b->setIcon(icon(ic));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        connect(b, &QToolButton::clicked, this, fn);
        return b;
    };
    search_ = new QLineEdit;
    search_->setObjectName(QStringLiteral("search"));
    search_->setPlaceholderText(tr("Search"));
    search_->setToolTip(tr("Search downloads (Ctrl+K)"));
    search_->setClearButtonEnabled(true);
    search_->setFocusPolicy(Qt::ClickFocus);
    search_->setMinimumWidth(140);
    search_->setMaximumWidth(380);
    search_->addAction(icon(Icon::Search), QLineEdit::LeadingPosition);
    new QShortcut(QKeySequence(QStringLiteral("Ctrl+K")), this, [this] {
        search_->setFocus();
        search_->selectAll();
    });

    smartBtn_ = new QPushButton;
    smartBtn_->setObjectName(QStringLiteral("smart"));
    smartBtn_->setCheckable(true);
    smartBtn_->setIcon(icon(Icon::Bolt));
    smartBtn_->setIconSize(QSize(16, 16));
    smartBtn_->setCursor(Qt::PointingHandCursor);
    smartBtn_->setToolTip(tr("When on, fdl remembers how you downloaded from a site (folder, quality, audio, subtitles) and "
                             "starts by itself when your last choices agree. If it isn't sure, it asks - once."));
    connect(smartBtn_, &QPushButton::clicked, this, [this](bool on) { client_.setSmart(on); });

    auto* add = new QPushButton(tr("Add URL"));
    add->setIcon(icon(Icon::Plus, true));
    add->setIconSize(QSize(16, 16));
    add->setObjectName(QStringLiteral("add"));
    add->setProperty("primary", true);
    add->setCursor(Qt::PointingHandCursor);
    connect(add, &QPushButton::clicked, this, [this] {
        DownloadRequest r;
        QString clip = QApplication::clipboard()->text().trimmed();
        if (QUrl(clip, QUrl::StrictMode).scheme().startsWith(QStringLiteral("http")) ||
            clip.startsWith(QStringLiteral("ftp://")))
            r.url = clip.toStdString();
        showAddDialog(r);
    });

    hl->addWidget(tool(Icon::Play, tr("Resume the selected downloads"), [this] {
        for (auto id : selectedIds()) resumeDownload(id);
    }));
    hl->addWidget(tool(Icon::Pause, tr("Pause the selected downloads"), [this] {
        for (auto id : selectedIds()) pauseDownload(id);
    }));
    hl->addWidget(tool(Icon::StopAll, tr("Pause every download"), [this] {
        for (const auto& r : model_->rows()) pauseDownload(r.rec.id);
    }));
    hl->addWidget(tool(Icon::Trash, tr("Remove the selected downloads from the list"), [this] { removeSelected(false); }));
    hl->addSpacing(8);
    hl->addWidget(search_, 1);
    hl->addStretch(1);
    hl->addWidget(smartBtn_);
    hl->addSpacing(4);
    hl->addWidget(add);
    col->addWidget(header);

    // title row: where we are, and the state chips
    auto* titleRow = new QHBoxLayout;
    titleRow->setContentsMargins(22, 8, 18, 6);
    titleRow->setSpacing(4);
    auto* titles = new QVBoxLayout;
    titles->setSpacing(0);
    title_ = new QLabel(tr("All downloads"));
    title_->setProperty("heading", true);
    subtitle_ = new QLabel;
    subtitle_->setProperty("muted", true);
    titles->addWidget(title_);
    titles->addWidget(subtitle_);
    titleRow->addLayout(titles);
    titleRow->addStretch(1);
    const std::pair<CategoryFilter::StateGroup, QString> groups[] = {
        {CategoryFilter::AnyState, tr("All")}, {CategoryFilter::Active, tr("Active")}, {CategoryFilter::Waiting, tr("Waiting")},
        {CategoryFilter::Completed, tr("Completed")}, {CategoryFilter::Failed, tr("Failed")}};
    for (const auto& [g, name] : groups) {
        auto* chip = new QPushButton(name);
        chip->setProperty("chip", true);
        chip->setCheckable(true);
        chip->setCursor(Qt::PointingHandCursor);
        chip->setChecked(g == CategoryFilter::AnyState);
        chip->setProperty("label", name);
        chip->setProperty("group", int(g));
        connect(chip, &QPushButton::clicked, this, [this, g = g] {
            for (auto* c : chips_) c->setChecked(c->property("group").toInt() == int(g));
            filter_->setGroup(g);
            updateEmptyState();
        });
        chips_.push_back(chip);
        titleRow->addWidget(chip);
    }
    col->addLayout(titleRow);

    // ---- the list ----
    filter_ = new CategoryFilter(this);
    filter_->setSourceModel(model_);
    filter_->setDynamicSortFilter(false);  // don't reshuffle rows on every progress tick
    filter_->sort(DownloadModel::Added, Qt::DescendingOrder);  // newest first
    connect(search_, &QLineEdit::textChanged, this, [this](const QString& t) {
        filter_->setText(t);
        updateEmptyState();
    });

    view_ = new QListView;
    view_->setObjectName(QStringLiteral("downloads"));
    view_->setModel(filter_);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    view_->setUniformItemSizes(true);
    view_->setMouseTracking(true);
    view_->setFrameShape(QFrame::NoFrame);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    auto* delegate = new DownloadDelegate(view_);
    view_->setItemDelegate(delegate);
    connect(delegate, &DownloadDelegate::actionClicked, this, [this](DownloadId id) {
        Row* r = model_->find(id);
        if (!r) return;
        switch (r->info.state) {
        case State::Completed:
            client_.send({{"type", "open"}, {"id", id}, {"folder", true}});  // the file manager, the file selected
            break;
        case State::Paused:
        case State::Failed: resumeDownload(id); break;
        default: pauseDownload(id); break;
        }
    });
    // With the panel off, clicking a download that isn't finished opens its progress window.
    connect(view_, &QListView::clicked, this, [this](const QModelIndex& idx) {
        if (detailEnabled_) return;
        auto id = idx.data(DownloadModel::IdRole).toLongLong();
        auto* r = model_->find(id);
        if (r && r->info.state != State::Completed) openProgress(id);
    });
    connect(view_, &QListView::doubleClicked, this, [this](const QModelIndex& idx) {
        auto id = idx.data(DownloadModel::IdRole).toLongLong();
        auto* r = model_->find(id);
        if (r && r->info.state == State::Completed)
            QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(r->info.path)));
        else
            openProgress(id);
    });
    connect(view_, &QListView::customContextMenuRequested, this, &MainWindow::contextMenu);
    connect(new QShortcut(QKeySequence::Delete, view_), &QShortcut::activated, this, [this] { removeSelected(false); });

    empty_ = new QLabel(tr("Nothing here yet.\nClick “Add URL”, copy a link, or send a video from your browser."));
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setProperty("muted", true);

    auto* listPane = new QWidget;
    auto* ll = new QVBoxLayout(listPane);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->setSpacing(0);
    ll->addWidget(view_, 1);
    ll->addWidget(empty_, 1);

    detail_ = new DetailPane;
    detail_->setMinimumHeight(170);
    detail_->hide();
    connect(detail_, &DetailPane::wantsHeight, this, [this](int want) {
        const int total = split_->height();
        const int pane = std::min(want, std::max(190, total * 58 / 100));
        if (detail_->height() >= pane) return;  // never shrink what the user may have set
        split_->setSizes({std::max(120, total - pane), pane});
    });
    connect(detail_, &DetailPane::expandToggled, this, [this](bool expanded) {
        const int total = split_->height();
        const int pane = expanded ? total * 80 / 100 : std::clamp(detail_->desiredHeight(detail_->width()), 190, std::max(190, total * 58 / 100));
        split_->setSizes({std::max(120, total - pane), pane});
    });
    auto* split = new QSplitter(Qt::Vertical);
    split_ = split;
    split->addWidget(listPane);
    split->addWidget(detail_);
    split->setStretchFactor(0, 1);
    split->setChildrenCollapsible(false);
    col->addWidget(split, 1);
    root->addWidget(content, 1);
    setCentralWidget(central);

    // The selected download's details under the list (one download; several = none).
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { showDetail(); });

    // ---- status bar: speed and counts, free space, the engine ----
    status_ = new QLabel(tr("Idle"));
    status_->setContentsMargins(14, 0, 0, 0);
    disk_ = new QLabel;
    disk_->setProperty("pill", true);
    engine_ = new QLabel(tr("Engine ready"));
    engine_->setProperty("pill", true);
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(status_, 1);
    // The queue: how many downloads run at once; the others wait their turn.
    queueSpin_ = new QSpinBox;
    queueSpin_->setRange(1, 64);
    queueSpin_->setPrefix(tr("Running at once: "));
    queueSpin_->setFixedHeight(28);  // as tall as the status chips beside it, not a form field
    queueSpin_->setStyleSheet(QStringLiteral("QSpinBox { padding: 0 22px 0 10px; border-radius: 8px; } "
                                             "QSpinBox::up-button, QSpinBox::down-button { width: 18px; }"));
    queueSpin_->setToolTip(tr("How many downloads run at the same time; the rest wait in the queue."));
    queueSpin_->setValue(settings_.maxConcurrent);
    connect(queueSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int n) {
        if (n == settings_.maxConcurrent) return;
        settings_.maxConcurrent = n;
        client_.setSettings(settings_, false);
    });
    updateBtn_ = new QPushButton;
    updateBtn_->setProperty("pill", true);
    updateBtn_->setCursor(Qt::PointingHandCursor);
    updateBtn_->setFlat(true);
    updateBtn_->hide();
    connect(updateBtn_, &QPushButton::clicked, this, &MainWindow::updateClicked);
    statusBar()->addPermanentWidget(updateBtn_);
    statusBar()->addPermanentWidget(queueSpin_);
    statusBar()->addPermanentWidget(disk_);
    statusBar()->addPermanentWidget(engine_);
    rebuildCategoryTree();
    syncSmartUi();
    updateEmptyState();

    connect(model_, &DownloadModel::rowChanged, this, [this](DownloadId id) {
        if (auto dlg = progress_.value(id))
            if (auto* r = model_->find(id)) dlg->update(r->info);
        if (detail_->id() == id) showDetail();
    });
    connect(model_, &QAbstractItemModel::rowsInserted, this, [this] {
        filter_->sort(DownloadModel::Added, Qt::DescendingOrder);
        updateEmptyState();
    });
    connect(model_, &QAbstractItemModel::rowsRemoved, this, [this] {
        updateEmptyState();
        showDetail();
    });
}

void MainWindow::showDetail() {
    auto sel = selectedIds();
    const Row* r = detailEnabled_ && sel.size() == 1 ? model_->find(sel.front()) : nullptr;
    const DownloadId before = detail_->id();
    const bool wasHidden = detail_->isHidden();
    detail_->setRow(r);
    if (r && (wasHidden || detail_->id() != before)) {
        // A different download: room for all its connections, but the list keeps most of the window.
        const int pane = std::clamp(detail_->desiredHeight(detail_->width()), 190, std::max(190, split_->height() * 58 / 100));
        split_->setSizes({std::max(120, split_->height() - pane), pane});
    }
    if (detail_->id() != before) watchOpenDialogs();  // the daemon sends segments for the selected one
}

// Folders of the latest downloads, newest first: the drop-down's "Recent folders".
QStringList MainWindow::recentFolders() const {
    QStringList out;
    const auto& rows = model_->rows();
    for (auto it = rows.rbegin(); it != rows.rend() && out.size() < 10; ++it) {
        QString dir = !it->rec.path.empty() ? QFileInfo(QString::fromStdString(it->rec.path)).absolutePath()
                                            : QString::fromStdString(it->rec.request.dir);
        if (!dir.isEmpty() && !out.contains(dir)) out << dir;
    }
    return out;
}

void MainWindow::updateEmptyState() {
    bool none = filter_->rowCount() == 0;
    empty_->setVisible(none);
    view_->setVisible(!none);
}

// Counts on the sidebar entries and the chips, the title, the status bar.
void MainWindow::updateCounts() {
    int all = 0, active = 0, waiting = 0, done = 0, failed = 0, shown = 0, downloading = 0;
    QHash<QString, int> perCategory;
    double speed = 0;
    int queued = 0;
    for (const auto& r : model_->rows()) {
        ++all;
        switch (CategoryFilter::groupOf(r.info.state)) {
        case CategoryFilter::Active: ++active; break;
        case CategoryFilter::Waiting: ++waiting; break;
        case CategoryFilter::Completed: ++done; break;
        case CategoryFilter::Failed: ++failed; break;
        default: break;
        }
        if (r.info.state == State::Downloading) {
            ++downloading;
            speed += r.info.speed;
        }
        if (r.info.state == State::Queued) ++queued;
        ++perCategory[QString::fromStdString(r.rec.category)];
    }
    for (int k = 0; k < tree_->topLevelItemCount(); ++k) {
        auto* it = tree_->topLevelItem(k);
        if (it->data(0, SidebarDelegate::SectionRole).toBool()) continue;
        int n = CategoryFilter::Kind(it->data(0, kKindRole).toInt()) == CategoryFilter::All
                    ? all
                    : perCategory.value(it->data(0, Qt::UserRole + 2).toString());
        if (it->data(0, SidebarDelegate::CountRole).toInt() != n) it->setData(0, SidebarDelegate::CountRole, n);
    }
    const int counts[] = {all, active, waiting, done, failed};
    for (std::size_t k = 0; k < chips_.size(); ++k) {
        QString text = chips_[k]->property("label").toString() + (counts[k] ? QStringLiteral("  %1").arg(counts[k]) : QString());
        if (chips_[k]->text() != text) chips_[k]->setText(text);
    }
    shown = filter_->rowCount();
    if (auto* cur = tree_->currentItem()) title_->setText(cur->text(0));
    subtitle_->setText(downloading ? tr("%n item(s) · %1 downloading", "", shown).arg(downloading) : tr("%n item(s)", "", shown));
    status_->setText(downloading ? tr("↓ %1   ·   %2 active%3").arg(humanSpeed(speed)).arg(downloading)
                                       .arg(queued ? tr("   ·   %1 waiting").arg(queued) : QString())
                                 : (queued ? tr("%1 waiting").arg(queued) : tr("Idle")));
    speedCard_->push(speed, downloading);
    if (tray_) tray_->setToolTip(QStringLiteral("fdl — ") + status_->text());
}

void MainWindow::updateDisk() {
    QString dir = QString::fromStdString(settings_.downloadDir.empty() ? defaultDownloadDir().string() : settings_.downloadDir);
    QStorageInfo st(dir);
    if (st.isValid() && st.isReady()) disk_->setText(tr("%1 free").arg(humanSize(double(st.bytesAvailable()))));
    else disk_->clear();
    disk_->setVisible(!disk_->text().isEmpty());
}

void MainWindow::rebuildCategoryTree() {
    tree_->clear();
    auto add = [&](const QString& name, CategoryFilter::Kind k, const QString& cat = {}, Icon ic = Icon::Folder) {
        auto* it = new QTreeWidgetItem(tree_);
        it->setText(0, name);
        it->setIcon(0, icon(ic));
        it->setData(0, kKindRole, int(k));
        it->setData(0, Qt::UserRole + 2, cat);
        return it;
    };
    auto* all = add(tr("All downloads"), CategoryFilter::All, {}, Icon::Grid);
    if (!settings_.categories.empty()) {
        auto* label = new QTreeWidgetItem(tree_);
        label->setText(0, tr("CATEGORIES"));
        label->setData(0, SidebarDelegate::SectionRole, true);
        label->setFlags(Qt::ItemIsEnabled);
    }
    for (const auto& c : settings_.categories)
        add(QString::fromStdString(c.name), CategoryFilter::Category, QString::fromStdString(c.name),
            categoryIcon(QString::fromStdString(c.name)));
    tree_->setCurrentItem(all);
    updateCounts();
    updateDisk();
}

void MainWindow::buildTray() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    tray_ = new QSystemTrayIcon(windowIcon(), this);
    auto* menu = new QMenu(this);
    menu->addAction(tr("Show fdl"), this, [this] {
        showNormal();
        raise();
        activateWindow();
    });
    menu->addAction(tr("Add URL…"), this, [this] { showAddDialog({}); });
    smartAction_ = menu->addAction(tr("Smart downloads"), this, [this](bool on) { client_.setSmart(on); });
    smartAction_->setCheckable(true);
    smartAction_->setChecked(settings_.smartDownloads);
    menu->addAction(tr("Stop all"), this, [this] {
        for (const auto& r : model_->rows()) pauseDownload(r.rec.id);
    });
    menu->addSeparator();
    menu->addAction(tr("Close window"), this, &MainWindow::quit);
    menu->addAction(tr("Quit fdl (stops downloads)"), this, [this] {
        client_.quitDaemon();
        quit();
    });
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r != QSystemTrayIcon::Trigger) return;
        if (isVisible() && !isMinimized()) hide();
        else {
            showNormal();
            raise();
            activateWindow();
        }
    });
    tray_->show();
}

void MainWindow::applySettings() {
    applyTheme(*qobject_cast<QApplication*>(QApplication::instance()), QString::fromStdString(settings_.theme),
               QString::fromStdString(settings_.accent));
    if (themeBtn_) {
        themeBtn_->setIcon(icon(tokens().dark ? Icon::Sun : Icon::Moon));
        themeBtn_->setToolTip(tokens().dark ? tr("Switch to the light theme") : tr("Switch to the dark theme"));
    }
    if (queueSpin_) {
        QSignalBlocker block(queueSpin_);
        queueSpin_->setValue(settings_.maxConcurrent);
    }
    clipboard_->setEnabled(settings_.monitorClipboard && !helper_);
    clipboard_->setExtensions(toQStringList(settings_.clipboardExtensions));
}

void MainWindow::saveScreenshots(const QString& base) {
    resize(1180, 760);  // a typical window; the offscreen screen is smaller than the real ones
    QCoreApplication::processEvents();
    auto pick = [this](auto&& wanted) {
        for (int k = 0; k < filter_->rowCount(); ++k) {
            auto idx = filter_->index(k, 0);
            if (wanted(idx)) {
                view_->setCurrentIndex(idx);
                return true;
            }
        }
        return false;
    };
    auto settle = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    auto running = [](const QModelIndex& i) { return State(i.data(DownloadModel::StateRole).toInt()) == State::Downloading; };
    auto done = [](const QModelIndex& i) { return State(i.data(DownloadModel::StateRole).toInt()) == State::Completed; };
    // A finished download: its details (a long address among them) must not widen the window.
    const int w0 = width();
    if (pick(done)) {
        settle(800);
        std::fprintf(stderr, "finished download selected: window width %d -> %d\n", w0, width());
        grab().save(base + QStringLiteral("-completed.png"));
    }
    // A running one: the connections.
    pick(running);
    settle(2500);
    grab().save(base + QStringLiteral("-main.png"));
    // The Add dialog for a real address: after the server's answer, and before it (nothing may move).
    for (const auto& r : model_->rows())
        if (r.info.state == State::Downloading) {
            DownloadRequest req;
            req.url = r.info.url;
            AddDownloadDialog dlg(settings_, req, nullptr);
            dlg.show();
            QCoreApplication::processEvents();
            const QSize before = dlg.size();
            dlg.grab().save(base + QStringLiteral("-add-checking.png"));
            settle(1500);
            std::fprintf(stderr, "add dialog size: %dx%d while checking, %dx%d after the answer\n", before.width(), before.height(),
                         dlg.width(), dlg.height());
            dlg.grab().save(base + QStringLiteral("-add.png"));
            break;
        }
    {   // the other dialogs, with sample content
        SettingsDialog settings(settings_, nullptr);
        settings.show();
        QCoreApplication::processEvents();
        settings.grab().save(base + QStringLiteral("-settings.png"));
        CleanupDialog cleanup({{"/tmp/example.mkv.part", 734003200, "Partial download"}, {"/tmp/clip.fdl.json", 2048, "Resume data"}}, nullptr);
        cleanup.show();
        QCoreApplication::processEvents();
        cleanup.grab().save(base + QStringLiteral("-cleanup.png"));
        nlohmann::json q{{"title", "Minutes with the co-founder"}, {"entries", nlohmann::json::array()}};
        for (int i = 1; i <= 12; ++i)
            q["entries"].push_back({{"title", "Part " + std::to_string(i) + ": a talk about video"}, {"duration", 120.0 + i * 37}, {"available", i != 5}});
        PlaylistDialog playlist(q, nullptr);
        playlist.show();
        QCoreApplication::processEvents();
        playlist.grab().save(base + QStringLiteral("-playlist.png"));
    }
    for (const auto& r : model_->rows())
        if (r.info.state == State::Downloading) {
            openProgress(r.rec.id);
            QCoreApplication::processEvents();
            if (auto dlg = progress_.value(r.rec.id)) {
                dlg->grab().save(base + QStringLiteral("-progress.png"));
                for (auto* b : dlg->findChildren<QPushButton*>())
                    if (b->text().startsWith(QStringLiteral("Details"))) b->click();
                QEventLoop again;
                QTimer::singleShot(2500, &again, &QEventLoop::quit);
                again.exec();
                dlg->grab().save(base + QStringLiteral("-progress-details.png"));
            }
            break;
        }
}

void MainWindow::showInitial() {
    if (sized_) show();
    else showMaximized();
}

void MainWindow::showAndRaise() {
    helper_ = false;  // somebody wants the window: it stays
    if (isMinimized()) setWindowState(windowState() & ~Qt::WindowMinimized);
    if (!isVisible()) showInitial();  // an already open window keeps its size and state
    raise();
    activateWindow();
    if (windowHandle()) windowHandle()->requestActivate();
    // Wayland compositors may refuse to move focus to a window that nobody clicked in: then the
    // best that can be done is to make the window flag itself ("fdl is ready", the taskbar).
    QTimer::singleShot(500, this, [this] {
        if (isActiveWindow()) return;
        // Qt can't flag a window on Wayland, but the desktop can: a notification from fdl whose
        // click the shell answers by focusing fdl's window (it has the click, we don't).
        static const QString exe = QStandardPaths::findExecutable(QStringLiteral("notify-send"));
        if (exe.isEmpty()) return;
        QProcess::startDetached(exe, {QStringLiteral("-a"), QStringLiteral("fdl"), QStringLiteral("-h"), QStringLiteral("string:desktop-entry:fdl"),
                                      QStringLiteral("-i"), QStringLiteral("folder-download"), tr("fdl is open"),
                                      tr("The desktop wouldn't bring the window to the front by itself: click here.")});
    });
}

void MainWindow::onRow(const Row& row) {
    model_->upsert(row);
    filter_->invalidate();
}

// The self-updater's state (see service/.../Updater.hpp): a chip in the status bar while there is
// something to do, a message when the person asked and nothing is new.
void MainWindow::onUpdate(const nlohmann::json& s) {
    updatePhase_ = s.value("phase", std::string{});
    updateVersion_ = s.value("version", std::string{});
    updatePage_ = s.value("page", std::string{});
    updateManual_ = s.value("manual", false);
    const QString version = QString::fromStdString(updateVersion_);
    QString text;
    if (updatePhase_ == "available") text = tr("Update %1 available").arg(version);
    else if (updatePhase_ == "downloading") {
        const auto total = s.value("total", std::int64_t{0}), done = s.value("done", std::int64_t{0});
        text = total > 0 ? tr("Downloading update… %1%").arg(static_cast<int>(done * 100 / total)) : tr("Downloading update…");
    } else if (updatePhase_ == "installing") text = tr("Installing update…");
    else if (updatePhase_ == "installed") text = tr("Updated to %1: restart fdl").arg(version);
    else if (updatePhase_ == "failed" && updateAsked_) text = tr("Update failed");
    updateBtn_->setText(text);
    updateBtn_->setToolTip(QString::fromStdString(s.value("error", std::string{})));
    updateBtn_->setVisible(!text.isEmpty());
    if (updateAsked_ && updatePhase_ == "uptodate") {
        updateAsked_ = false;
        statusBar()->showMessage(tr("fdl is up to date (%1)").arg(QString::fromStdString(s.value("current", std::string{}))), 6000);
    } else if (updateAsked_ && updatePhase_ == "failed") {
        updateAsked_ = false;
        QMessageBox::warning(this, tr("Update"), QString::fromStdString(s.value("error", std::string{})));
    } else if (updatePhase_ == "available" && updateAsked_) {
        updateAsked_ = false;
        updateClicked();
    }
}

void MainWindow::updateClicked() {
    auto openPage = [this] { if (!updatePage_.empty()) QDesktopServices::openUrl(QUrl(QString::fromStdString(updatePage_))); };
    if (updatePhase_ == "installed") {
        QMessageBox::information(this, tr("Update installed"), tr("fdl %1 is installed. Quit fdl from the tray icon and start it again to use it.").arg(QString::fromStdString(updateVersion_)));
    } else if (updatePhase_ == "available") {
        QMessageBox box(this);
        box.setWindowTitle(tr("Update available"));
        box.setText(tr("fdl %1 is available.").arg(QString::fromStdString(updateVersion_)));
        box.setInformativeText(updateManual_ ? tr("This copy of fdl cannot update itself (it was installed by a package manager or Flatpak): update it the way you installed it, or download the new version from the release page.")
                                             : tr("Downloads in progress are kept: they continue after the restart."));
        auto* install = updateManual_ ? nullptr : box.addButton(tr("Install now"), QMessageBox::AcceptRole);
        auto* page = box.addButton(tr("Release page"), QMessageBox::ActionRole);
        box.addButton(tr("Later"), QMessageBox::RejectRole);
        box.exec();
        if (install && box.clickedButton() == install) client_.installUpdate();
        else if (box.clickedButton() == page) openPage();
    } else if (updatePhase_ == "failed") {
        openPage();
    }
}

void MainWindow::onNotice(const QString& title, const QString& text, bool warning) {
    statusBar()->showMessage(title + QStringLiteral(": ") + text, 8000);
    if (tray_ && !isVisible())
        tray_->showMessage(title, text, warning ? QSystemTrayIcon::Warning : QSystemTrayIcon::Information, warning ? 8000 : 4000);
}

// Download folders (and every folder a listed download uses), minus what unfinished
// downloads in the list still need.
void MainWindow::cleanUpLeftovers() {
    std::filesystem::path base = settings_.downloadDir.empty() ? defaultDownloadDir() : std::filesystem::path(settings_.downloadDir);
    std::vector<std::filesystem::path> dirs{base};
    for (const auto& c : settings_.categories)
        if (std::filesystem::path f(c.folder); !f.empty()) dirs.push_back(f.is_absolute() ? f : base / f);
    std::vector<std::string> keep;
    for (const auto& r : model_->rows()) {
        std::filesystem::path p = !r.rec.path.empty() ? std::filesystem::path(r.rec.path)
                                                      : std::filesystem::path(r.rec.request.dir) / r.rec.request.fileName;
        if (p.has_parent_path()) dirs.push_back(p.parent_path());
        if (r.info.state != State::Completed && p.has_filename()) keep.push_back(p.stem().string());
    }
    CleanupDialog dlg(findLeftovers(dirs, keep), this);
    dlg.exec();
}

// ---- questions from the daemon ---------------------------------------------------------------

void MainWindow::handleAsk(const nlohmann::json& question) {
    asks_.push_back(question);
    if (asking_) return;
    asking_ = true;
    QTimer::singleShot(0, this, [this] {  // a dialog runs its own event loop: not from inside the socket's handler
        while (!asks_.empty()) {
            auto q = std::move(asks_.front());
            asks_.pop_front();
            if (q.value("kind", std::string{}) == "playlist") askPlaylist(q);
            else if (q.value("kind", std::string{}) == "media") askMedia(q);
            else askFile(q);
        }
        asking_ = false;
        // Started only to ask, and nothing else to show: done.
        if (helper_ && !isVisible()) QTimer::singleShot(1500, this, [this] {
            if (helper_ && !isVisible() && !asking_) qApp->quit();
        });
    });
}

void MainWindow::askFile(const nlohmann::json& q) {
    DownloadRequest prefill = q.at("request").get<DownloadRequest>();
    AddDownloadDialog dlg(settings_, prefill, isVisible() ? this : nullptr);
    if (auto preferred = q.value("preferredDir", std::string{}); !preferred.empty()) dlg.setPreferredDir(preferred);
    dlg.setRecentFolders(recentFolders());
    dlg.raise();
    dlg.activateWindow();
    nlohmann::json a{{"accepted", false}};
    if (dlg.exec() == QDialog::Accepted)
        a = {{"accepted", true}, {"request", dlg.request()}, {"startNow", dlg.startNow()},
             {"dirChanged", dlg.dirChanged()}, {"renamed", dlg.renamed()}};
    client_.answer(q.value("askId", std::int64_t{0}), a);
}

void MainWindow::askMedia(const nlohmann::json& q) {
    const MediaInfo info = mediaInfoFromJson(q.at("info"));
    MediaDownloadDialog::Defaults d;
    d.title = q.value("title", info.title);
    d.preselected = q.at("preselected").get<Choice>();
    d.subs = q.value("subs", std::vector<std::string>{});
    d.subFormat = q.value("subFormat", std::string{"vtt"});
    d.smart = settings_.smartDownloads;
    d.baseFolder = settings_.downloadDir.empty() ? defaultDownloadDir().string() : settings_.downloadDir;
    if (auto remembered = q.value("remembered", std::string{}); !remembered.empty()) d.preselected.format = remembered;
    d.defaultDir = [this, &info](const std::string& option, const std::string& audio) {
        auto sel = selectMedia(info, option, audio);
        return settings_.dirFor("media." + (sel ? sel->ext : std::string("mp4"))).string();
    };
    MediaDownloadDialog dlg(info, d, isVisible() ? this : nullptr);
    dlg.setRecentFolders(recentFolders());
    dlg.raise();
    dlg.activateWindow();
    nlohmann::json a{{"accepted", false}};
    if (dlg.exec() == QDialog::Accepted)
        a = {{"accepted", true}, {"option", dlg.option()}, {"audio", dlg.audioLanguage()}, {"subs", dlg.subtitleLanguages()},
             {"subFormat", dlg.subtitleFormat()}, {"dirChanged", dlg.dirChanged()}, {"dir", dlg.dir()},
             {"renamed", dlg.renamed()}, {"title", dlg.title()}};
    client_.answer(q.value("askId", std::int64_t{0}), a);
}

void MainWindow::askPlaylist(const nlohmann::json& q) {
    PlaylistDialog dlg(q, isVisible() ? this : nullptr);
    dlg.raise();
    dlg.activateWindow();
    nlohmann::json a{{"accepted", false}};
    if (dlg.exec() == QDialog::Accepted) a = {{"accepted", true}, {"selected", dlg.selected()}, {"option", dlg.option()}};
    client_.answer(q.value("askId", std::int64_t{0}), a);
}

void MainWindow::showAddDialog(const DownloadRequest& prefill) {
    AddDownloadDialog dlg(settings_, prefill, this);
    dlg.setRecentFolders(recentFolders());
    if (dlg.exec() != QDialog::Accepted) return;
    client_.addConfirmed(dlg.request(), dlg.startNow(), dlg.dirChanged(), dlg.renamed());
}

void MainWindow::syncSmartUi() {
    if (smartBtn_) {
        QSignalBlocker block(smartBtn_);
        smartBtn_->setChecked(settings_.smartDownloads);
        smartBtn_->setText(settings_.smartDownloads ? tr("Smart: ON") : tr("Smart: OFF"));
    }
    if (smartAction_) {
        QSignalBlocker block(smartAction_);
        smartAction_->setChecked(settings_.smartDownloads);
    }
}

void MainWindow::pauseDownload(DownloadId id) { client_.pause(id); }
void MainWindow::resumeDownload(DownloadId id) {
    const auto it = client_.rows().find(id);
    if (it != client_.rows().end() && it->second.info.state == State::Failed) {
        const DownloadInfo& i = it->second.info;
        if (i.dead) {  // nothing here can bring it back: say why instead of failing again
            QMessageBox::information(this, tr("This download can't continue"), QString::fromStdString(i.error));
            return;
        }
        if (i.restartable) {  // the partial data is unusable: only a fresh start helps, and it throws that data away
            QMessageBox box(QMessageBox::Question, tr("Start over?"), QString::fromStdString(i.error), QMessageBox::NoButton, this);
            box.setInformativeText(tr("Restarting deletes what was downloaded so far, including its temporary files, and "
                                      "downloads it again from the beginning."));
            auto* yes = box.addButton(tr("Restart from scratch"), QMessageBox::AcceptRole);
            box.addButton(tr("Cancel"), QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() == yes) client_.restart(id);
            return;
        }
    }
    client_.resume(id);
}

QList<DownloadId> MainWindow::selectedIds() const {
    QList<DownloadId> ids;
    for (const auto& idx : view_->selectionModel()->selectedIndexes())
        ids << idx.data(DownloadModel::IdRole).toLongLong();
    return ids;
}

void MainWindow::removeSelected(bool deleteFiles) {
    auto ids = selectedIds();
    if (ids.isEmpty()) return;
    if (deleteFiles &&
        QMessageBox::question(this, tr("Delete files"), tr("Delete %n download(s) and their files from disk?", "", int(ids.size()))) !=
            QMessageBox::Yes)
        return;
    for (auto id : ids) client_.remove(id, deleteFiles);  // the rows go when the daemon says so
}

void MainWindow::openProgress(DownloadId id) {
    if (auto dlg = progress_.value(id)) {
        dlg->raise();
        dlg->activateWindow();
        return;
    }
    auto* dlg = new ProgressDialog(id, this);
    connect(dlg, &ProgressDialog::pauseRequested, this, [this](DownloadId i) { pauseDownload(i); });
    connect(dlg, &ProgressDialog::showFolderRequested, this, [this](DownloadId i) { client_.send({{"type", "open"}, {"id", i}, {"folder", true}}); });
    connect(dlg, &ProgressDialog::resumeRequested, this, [this](DownloadId i) { resumeDownload(i); });
    connect(dlg, &QObject::destroyed, this, [this] { watchOpenDialogs(); });
    progress_[id] = dlg;
    watchOpenDialogs();
    if (auto* r = model_->find(id)) dlg->update(r->info);
    dlg->show();
}

// The daemon sends segments and connections only for the downloads whose dialog is open.
void MainWindow::watchOpenDialogs() {
    std::vector<DownloadId> ids;
    for (auto it = progress_.begin(); it != progress_.end(); ++it)
        if (it.value()) ids.push_back(it.key());
    if (detail_ && detail_->id() && std::find(ids.begin(), ids.end(), detail_->id()) == ids.end()) ids.push_back(detail_->id());
    client_.watch(ids);
}

void MainWindow::openSettings(int page) {
    SettingsDialog dlg(settings_, this);
    dlg.showPage(SettingsDialog::Page(page));
    if (dlg.exec() != QDialog::Accepted) return;
    settings_ = dlg.settings();
    client_.setSettings(settings_, dlg.forgetHabits());
    applySettings();
    rebuildCategoryTree();
    syncSmartUi();
}

void MainWindow::contextMenu(const QPoint& pos) {
    auto idx = view_->indexAt(pos);
    if (!idx.isValid()) return;
    auto id = idx.data(DownloadModel::IdRole).toLongLong();
    Row* r = model_->find(id);
    if (!r) return;
    QMenu m;
    bool done = r->info.state == State::Completed;
    QString path = QString::fromStdString(r->rec.path);
    if (done) {
        m.addAction(tr("Open"), this, [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
    }
    if (!path.isEmpty())
        m.addAction(tr("Show in folder"), this, [this, id] { client_.send({{"type", "open"}, {"id", id}, {"folder", true}}); });
    if (!done) {
        m.addAction(tr("Resume"), this, [this] { for (auto i : selectedIds()) resumeDownload(i); });
        m.addAction(tr("Stop"), this, [this] { for (auto i : selectedIds()) pauseDownload(i); });
        m.addAction(tr("Progress…"), this, [this, id] { openProgress(id); });
    }
    m.addSeparator();
    QString url = QString::fromStdString(r->info.url);
    m.addAction(tr("Copy URL"), this, [url] { QApplication::clipboard()->setText(url); });
    m.addAction(tr("Remove from list"), this, [this] { removeSelected(false); });
    m.addAction(tr("Delete with file"), this, [this] { removeSelected(true); });
    m.exec(view_->viewport()->mapToGlobal(pos));
}

void MainWindow::closeEvent(QCloseEvent* e) {
    // A window the person sized stays that size; one left maximized (or never touched) opens
    // maximized next time.
    {
        QSettings st(QStringLiteral("fdl"), QStringLiteral("fdl"));
        if (!isVisible()) {  // never shown (tray helper): nothing to learn
        } else if (isMaximized() || isFullScreen()) st.remove(QStringLiteral("window/geometry"));
        else st.setValue(QStringLiteral("window/geometry"), saveGeometry());
    }
    // The window is only a view: closing it leaves the downloads running in the daemon.
    e->accept();
    quitting_ = true;
    qApp->quit();
}

// The engine leaves when it is idle and nobody is looking: it must know when somebody is.
void MainWindow::showEvent(QShowEvent* e) {
    QMainWindow::showEvent(e);
    client_.sendPresence(true);
}

void MainWindow::hideEvent(QHideEvent* e) {
    QMainWindow::hideEvent(e);
    if (!isMinimized()) client_.sendPresence(false);  // minimized is still open
}

void MainWindow::quit() {
    quitting_ = true;
    close();
}

}  // namespace fdl

#include "fdl/gui/app/MainWindow.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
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
#include <QMessageBox>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStatusBar>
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

#include "fdl/gui/dialogs/AddDownloadDialog.hpp"
#include "fdl/gui/app/ClipboardWatcher.hpp"
#include "fdl/gui/app/DownloadModel.hpp"
#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/dialogs/ProgressDialog.hpp"
#include "fdl/gui/dialogs/SettingsDialog.hpp"
#include "fdl/gui/media/Languages.hpp"
#include "fdl/gui/media/MediaJob.hpp"
#include "fdl/gui/dialogs/CleanupDialog.hpp"
#include "fdl/gui/dialogs/MediaDownloadDialog.hpp"
#include "fdl/gui/media/MediaResolver.hpp"
#include "fdl/gui/media/YtdlpJob.hpp"
#include "fdl/gui/ui/Theme.hpp"
#include "fdl/net/Url.hpp"

namespace fdl {

// Filters the table by the category tree selection.
class CategoryFilter : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    enum Kind { All, Unfinished, Finished, Queued, Category };
    void set(Kind k, const QString& cat = {}) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
        kind_ = k;
        cat_ = cat;
        endFilterChange();
#else
        kind_ = k;
        cat_ = cat;
        invalidateFilter();
#endif
    }

    void setText(const QString& t) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        beginFilterChange();
        text_ = t.trimmed();
        endFilterChange();
#else
        text_ = t.trimmed();
        invalidateFilter();
#endif
    }

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
        auto idx = sourceModel()->index(row, 0, parent);
        if (!text_.isEmpty() && !idx.data(Qt::DisplayRole).toString().contains(text_, Qt::CaseInsensitive)) return false;
        auto state = State(idx.data(DownloadModel::StateRole).toInt());
        switch (kind_) {
        case All: return true;
        case Unfinished: return state != State::Completed;
        case Finished: return state == State::Completed;
        case Queued: return state == State::Queued;
        case Category: return idx.data(DownloadModel::CategoryRole).toString() == cat_;
        }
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
    Kind kind_ = All;
    QString cat_, text_;
};

namespace {
constexpr int kKindRole = Qt::UserRole + 1;

QStringList toQStringList(const std::vector<std::string>& v) {
    QStringList l;
    for (const auto& s : v) l << QString::fromStdString(s);
    return l;
}
}  // namespace

MainWindow::MainWindow(std::unique_ptr<Store> store, QWidget* parent)
    : QMainWindow(parent), store_(std::move(store)) {
    settings_ = Settings::defaults();
    if (auto saved = store_->setting("settings")) {
        try {
            settings_ = nlohmann::json::parse(*saved).get<Settings>();
        } catch (const std::exception&) {
            settings_ = Settings::defaults();  // unreadable: start from defaults
        }
    }
    if (auto saved = store_->setting("habits")) {
        try {
            habits_ = Habits::fromJson(nlohmann::json::parse(*saved));
        } catch (const std::exception&) {
            habits_ = Habits{};  // unreadable: learn again
        }
    }
    // Smart downloads became the default: carry older installs (saved as "off" before it existed) over once.
    if (!store_->setting("smartDefaultApplied")) {
        settings_.smartDownloads = true;
        store_->setSetting("settings", nlohmann::json(settings_).dump());
        store_->setSetting("smartDefaultApplied", "1");
    }
    // The default max connections went from 8 to 16 (the adaptive controller only adds
    // connections while the speed improves): move installs that still have the old default.
    if (!store_->setting("connections16Applied")) {
        if (settings_.connections == 8) settings_.connections = 16;
        store_->setSetting("settings", nlohmann::json(settings_).dump());
        store_->setSetting("connections16Applied", "1");
    }
    applyTheme(*qobject_cast<QApplication*>(QApplication::instance()), QString::fromStdString(settings_.theme));
    engine_ = std::make_unique<Engine>(settings_);
    model_ = new DownloadModel(this);
    resolver_ = new MediaResolver(*engine_, this);

    buildUi();
    buildTray();

    clipboard_ = new ClipboardWatcher(this);
    connect(clipboard_, &ClipboardWatcher::urlCopied, this, [this](const QString& url) {
        DownloadRequest r;
        r.url = url.toStdString();
        showAddDialog(r);
    });
    applySettings();

    // Engine events arrive on the engine thread; hop to the GUI thread.
    engine_->onEvent([this](const DownloadInfo& i) {
        QMetaObject::invokeMethod(this, [this, i] { onEngineEvent(i); }, Qt::QueuedConnection);
    });

    // Restore history. Downloads that were active when we quit go back into the queue.
    for (auto& rec : store_->all()) {
        if (rec.state == State::Extracting) rec.state = State::Completed;  // download itself was done
        model_->addRecord(rec);
        if (rec.state == State::Completed) continue;
        bool wasActive = rec.state == State::Queued || rec.state == State::Downloading || rec.state == State::Probing;
        if (!rec.request.handler.empty()) {  // yt-dlp / media: driven by an ExternalJob
            if (wasActive) resumeDownload(rec.id);
            continue;
        }
        DownloadRequest req = rec.request;
        req.id = rec.id;
        req.startPaused = !wasActive;
        engine_->add(req);
    }

    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        double total = 0;
        int active = 0;
        for (const auto& r : model_->rows())
            if (r.info.state == State::Downloading) {
                total += r.info.speed;
                ++active;
            }
        if (++ticks_ % 5 == 0)  // save progress now and then, in case we get killed
            for (const auto& r : model_->rows())
                if (r.info.state == State::Downloading) persist(r);
        status_->setText(active ? tr("%1 active · %2").arg(active).arg(humanSpeed(total)) : tr("Idle"));
        updateCounts();
        if (tray_) tray_->setToolTip(QStringLiteral("fdl — ") + status_->text());
    });
    timer->start(1000);
}

MainWindow::~MainWindow() {
    engine_->shutdown();
    // External jobs die with us. Disconnect first so their rows keep the "active" state
    // and restart on the next launch, like engine downloads do.
    for (auto* job : std::as_const(jobs_)) {
        job->disconnect(this);
        delete job;
    }
    for (const auto& r : model_->rows()) persist(r);
}

void MainWindow::buildUi() {
    setWindowTitle(QStringLiteral("fdl"));
    resize(1120, 700);

    auto* central = new QWidget;
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---- header: search, the big smart switch, add ----
    auto* header = new QWidget;
    header->setObjectName(QStringLiteral("header"));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(20, 12, 20, 12);
    hl->setSpacing(12);
    auto* brand = new QLabel(QStringLiteral("fdl"));
    brand->setProperty("heading", true);
    search_ = new QLineEdit;
    search_->setObjectName(QStringLiteral("search"));
    search_->setPlaceholderText(tr("Search downloads"));
    search_->setClearButtonEnabled(true);
    search_->setFocusPolicy(Qt::ClickFocus);
    search_->setMinimumWidth(260);
    search_->setMaximumWidth(380);

    smartBtn_ = new QPushButton;
    smartBtn_->setObjectName(QStringLiteral("smart"));
    smartBtn_->setCheckable(true);
    smartBtn_->setCursor(Qt::PointingHandCursor);
    smartBtn_->setMinimumHeight(44);
    smartBtn_->setToolTip(tr("When on, fdl remembers how you downloaded from a site (folder, quality, audio, subtitles) and "
                             "starts by itself when your last choices agree. If it isn't sure, it asks - once."));
    connect(smartBtn_, &QPushButton::clicked, this, [this](bool on) { setSmart(on); });

    auto* add = new QPushButton(tr("＋  Add download"));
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

    auto* more = new QToolButton;
    more->setObjectName(QStringLiteral("tool"));
    more->setText(QStringLiteral("⚙"));
    more->setToolTip(tr("Options"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto* moreMenu = new QMenu(more);
    moreMenu->addAction(tr("Options…"), this, [this] { openSettings(SettingsDialog::General); });
    moreMenu->addAction(tr("Scheduler…"), this, [this] { openSettings(SettingsDialog::Scheduler); });
    moreMenu->addAction(tr("Clean up leftovers…"), this, &MainWindow::cleanUpLeftovers);
    more->setMenu(moreMenu);

    hl->addWidget(brand);
    hl->addSpacing(16);
    hl->addWidget(search_, 1);
    hl->addStretch(1);
    hl->addWidget(smartBtn_);
    hl->addWidget(add);
    hl->addWidget(more);
    root->addWidget(header);

    // ---- sidebar ----
    tree_ = new QTreeWidget;
    tree_->setObjectName(QStringLiteral("sidebar"));
    tree_->setHeaderHidden(true);
    tree_->setIndentation(14);
    tree_->setUniformRowHeights(true);
    tree_->setRootIsDecorated(false);
    tree_->setFocusPolicy(Qt::NoFocus);
    tree_->setMinimumWidth(180);
    tree_->setMaximumWidth(240);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* it) {
        if (!it) return;
        filter_->set(CategoryFilter::Kind(it->data(0, kKindRole).toInt()), it->data(0, Qt::UserRole + 2).toString());
        updateEmptyState();
    });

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
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(QString::fromStdString(r->rec.path)).absolutePath()));
            break;
        case State::Paused:
        case State::Failed: resumeDownload(id); break;
        default: pauseDownload(id); break;
        }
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

    empty_ = new QLabel(tr("Nothing here yet.\nClick “Add download”, copy a link, or send a video from your browser."));
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setProperty("muted", true);

    // ---- actions over the list ----
    auto tool = [this](const QString& text, const QString& tip, auto fn) {
        auto* b = new QToolButton;
        b->setObjectName(QStringLiteral("tool"));
        b->setText(text);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, fn);
        return b;
    };
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(10, 8, 10, 0);
    bar->setSpacing(2);
    bar->addWidget(tool(tr("▶  Resume"), tr("Resume the selected downloads"), [this] {
        for (auto id : selectedIds()) resumeDownload(id);
    }));
    bar->addWidget(tool(tr("❚❚  Pause"), tr("Pause the selected downloads"), [this] {
        for (auto id : selectedIds()) pauseDownload(id);
    }));
    bar->addWidget(tool(tr("■  Pause all"), tr("Pause every download"), [this] {
        for (const auto& r : model_->rows()) pauseDownload(r.rec.id);
    }));
    bar->addWidget(tool(tr("🗑  Remove"), tr("Remove the selected downloads from the list"), [this] { removeSelected(false); }));
    bar->addStretch(1);

    auto* right = new QWidget;
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->setSpacing(0);
    rl->addLayout(bar);
    rl->addWidget(view_, 1);
    rl->addWidget(empty_, 1);

    auto* split = new QSplitter;
    split->addWidget(tree_);
    split->addWidget(right);
    split->setStretchFactor(1, 1);
    split->setChildrenCollapsible(false);
    root->addWidget(split, 1);
    setCentralWidget(central);

    status_ = new QLabel(tr("Idle"));
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addPermanentWidget(status_);
    rebuildCategoryTree();
    syncSmartUi();
    updateEmptyState();

    connect(model_, &DownloadModel::rowChanged, this, [this](DownloadId id) {
        if (auto dlg = progress_.value(id))
            if (auto* r = model_->find(id)) dlg->update(r->info);
    });
    connect(model_, &QAbstractItemModel::rowsInserted, this, [this] {
        filter_->sort(DownloadModel::Added, Qt::DescendingOrder);
        updateEmptyState();
    });
    connect(model_, &QAbstractItemModel::rowsRemoved, this, &MainWindow::updateEmptyState);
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

// Row counts next to the sidebar entries.
void MainWindow::updateCounts() {
    int all = 0, unfinished = 0, finished = 0, queued = 0;
    QHash<QString, int> perCategory;
    for (const auto& r : model_->rows()) {
        ++all;
        if (r.info.state == State::Completed) ++finished;
        else ++unfinished;
        if (r.info.state == State::Queued) ++queued;
        ++perCategory[QString::fromStdString(r.rec.category)];
    }
    auto walk = [&](auto&& self, QTreeWidgetItem* it) -> void {
        int n = 0;
        switch (CategoryFilter::Kind(it->data(0, kKindRole).toInt())) {
        case CategoryFilter::All: n = all; break;
        case CategoryFilter::Unfinished: n = unfinished; break;
        case CategoryFilter::Finished: n = finished; break;
        case CategoryFilter::Queued: n = queued; break;
        case CategoryFilter::Category: n = perCategory.value(it->data(0, Qt::UserRole + 2).toString()); break;
        }
        QString text = it->data(0, Qt::UserRole + 3).toString() + (n ? QStringLiteral("   %1").arg(n) : QString());
        if (it->text(0) != text) it->setText(0, text);
        for (int k = 0; k < it->childCount(); ++k) self(self, it->child(k));
    };
    for (int k = 0; k < tree_->topLevelItemCount(); ++k) walk(walk, tree_->topLevelItem(k));
}

void MainWindow::rebuildCategoryTree() {
    tree_->clear();
    auto add = [&](QTreeWidgetItem* parent, const QString& name, CategoryFilter::Kind k, const QString& cat = {},
                   QStyle::StandardPixmap icon = QStyle::SP_DirIcon) {
        auto* it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        it->setText(0, name);
        it->setData(0, kKindRole, int(k));
        it->setData(0, Qt::UserRole + 2, cat);
        it->setData(0, Qt::UserRole + 3, name);
        (void)icon;  // plain text entries with counts read cleaner than mixed system icons
        return it;
    };
    auto* all = add(nullptr, tr("All downloads"), CategoryFilter::All, {}, QStyle::SP_DirHomeIcon);
    for (const auto& c : settings_.categories)
        add(all, QString::fromStdString(c.name), CategoryFilter::Category, QString::fromStdString(c.name));
    add(nullptr, tr("Unfinished"), CategoryFilter::Unfinished, {}, QStyle::SP_BrowserReload);
    add(nullptr, tr("Finished"), CategoryFilter::Finished, {}, QStyle::SP_DialogApplyButton);
    add(nullptr, tr("Queued"), CategoryFilter::Queued, {}, QStyle::SP_MediaPause);
    tree_->expandAll();
    tree_->setCurrentItem(all);
    updateCounts();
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
    smartAction_ = menu->addAction(tr("Smart downloads"), this, [this](bool on) { setSmart(on); });
    smartAction_->setCheckable(true);
    smartAction_->setChecked(settings_.smartDownloads);
    menu->addAction(tr("Stop all"), this, [this] {
        for (const auto& r : model_->rows()) pauseDownload(r.rec.id);
    });
    menu->addSeparator();
    menu->addAction(tr("Quit"), this, &MainWindow::quit);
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
    applyTheme(*qobject_cast<QApplication*>(QApplication::instance()), QString::fromStdString(settings_.theme));
    engine_->setSettings(settings_);
    clipboard_->setEnabled(settings_.monitorClipboard);
    clipboard_->setExtensions(toQStringList(settings_.clipboardExtensions));
}

void MainWindow::onEngineEvent(const DownloadInfo& info) {
    if (MediaJob::isPartId(info.id)) {  // hidden stream download of a media job
        if (auto* job = qobject_cast<MediaJob*>(jobs_.value(MediaJob::parentOf(info.id)))) job->onPartEvent(info);
        return;
    }
    Row* r = model_->find(info.id);
    if (!r) return;  // removed meanwhile
    State before = r->rec.state;
    std::string pathBefore = r->rec.path;
    model_->apply(info);
    if (!info.path.empty() && info.path != pathBefore) {
        r->rec.path = info.path;
        QFileInfo fi(QString::fromStdString(info.path));
        r->rec.request.dir = fi.absolutePath().toStdString();
        r->rec.request.fileName = fi.fileName().toStdString();
        const Category* c = settings_.categoryFor(r->rec.request.fileName);
        r->rec.category = c ? c->name : std::string{};
    }
    std::string error = info.state == State::Failed ? info.error : std::string{};
    if (info.state == before && info.path == pathBefore && error == r->rec.error) return;
    r->rec.error = error;

    if (info.state == State::Completed) r->rec.finishedAt = QDateTime::currentSecsSinceEpoch();
    persist(*r);
    filter_->invalidate();
    if (before != info.state && tray_) {
        if (info.state == State::Completed && !info.extract.error.empty())
            tray_->showMessage(tr("Downloaded, but extraction failed"),
                               QString::fromStdString(info.fileName + ": " + info.extract.error),
                               QSystemTrayIcon::Warning, 8000);
        else if (info.state == State::Completed)
            tray_->showMessage(info.extract.active ? tr("Download complete and extracted") : tr("Download complete"),
                               QString::fromStdString(info.fileName), QSystemTrayIcon::Information, 5000);
        else if (info.state == State::Failed)
            tray_->showMessage(tr("Download failed"),
                               QString::fromStdString(info.fileName + ": " + info.error),
                               QSystemTrayIcon::Warning, 8000);
    }
}

void MainWindow::persist(const Row& row) {
    try {
        store_->upsert(row.rec);
    } catch (const std::exception& e) {
        statusBar()->showMessage(tr("Database error: %1").arg(QString::fromUtf8(e.what())), 5000);
    }
}

void MainWindow::showAddDialog(const DownloadRequest& prefill, bool silent, bool mediaPrepared, bool browser) {
    DownloadRequest req = prefill;
    bool start = true;
    bool external = !req.handler.empty();
    if (req.handler == "ytdlp") {
        req.dir = settings_.dirFor("video.mp4").string();  // the Video category folder
    } else if (external) {
        // media: the job picks Video/Music once it knows the format
        if (req.handler == "media" && !mediaPrepared) return prepareMediaAdd(req, silent, browser);
    } else if (!silent) {
        // Smart downloads: a click in the browser is the whole interaction. The folder is
        // what you chose last time for this kind of file from this site, else the default.
        const std::string key = Habits::fileKey(req.url);
        Verdict verdict = habits_.judge({key});
        if (settings_.smartDownloads && (browser || verdict.confident)) {
            req.dir = verdict.known ? verdict.choice.dir : std::string{};  // "" = the default folder of its category
            notifyAuto(QString::fromStdString(fileNameFromUrl(req.url)));
        } else {
            if (isHidden() || isMinimized()) showNormal();
            AddDownloadDialog dlg(settings_, prefill, this);
            if (verdict.known) dlg.setPreferredDir(verdict.choice.dir);
            dlg.setRecentFolders(recentFolders());
            dlg.raise();
            dlg.activateWindow();
            if (dlg.exec() != QDialog::Accepted) return;
            req = dlg.request();
            start = dlg.startNow();
            Choice c;
            c.dir = dlg.dirChanged() ? req.dir : std::string{};
            c.renamed = dlg.renamed();
            c.at = QDateTime::currentSecsSinceEpoch();
            habits_.record(key, c);
            saveHabits();
        }
    }
    DownloadRecord rec;
    rec.id = std::max<DownloadId>(store_->nextId(), model_->rows().empty() ? 1 : model_->rows().back().rec.id + 1);
    req.id = rec.id;
    req.startPaused = !start;
    rec.request = req;
    rec.state = start ? State::Queued : State::Paused;
    rec.addedAt = QDateTime::currentSecsSinceEpoch();
    if (!req.fileName.empty())
        if (const Category* c = settings_.categoryFor(req.fileName)) rec.category = c->name;
    persist(Row{rec, {}});
    model_->addRecord(rec);
    if (external) {
        resumeDownload(rec.id);
        return;
    }
    engine_->add(req);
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

void MainWindow::rememberSubtitleChoice(const std::vector<std::string>& languages, const std::string& format) {
    if (languages == settings_.subtitleLanguages && format == settings_.subtitleFormat) return;
    settings_.subtitleLanguages = languages;
    settings_.subtitleFormat = format == "srt" ? "srt" : "vtt";
    store_->setSetting("settings", nlohmann::json(settings_).dump());
}

// Before a video page becomes a download (the lookup is normally cached from the
// extension's format menu, so this is instant):
//  * if it is a download already in the list that didn't finish - typically because the
//    site's links expired - that one continues with the fresh links instead;
//  * else, if the video offers a choice, ask for the audio language and subtitles.
void MainWindow::prepareMediaAdd(const DownloadRequest& req, bool silent, bool browser) {
    auto data = QJsonDocument::fromJson(QByteArray::fromStdString(req.handlerData)).object();
    QJsonValue cookies = data.value(QStringLiteral("cookies"));
    MediaResolver::Context ctx{req.referrer, req.userAgent,
                               cookies.isArray() ? QJsonDocument(cookies.toArray()).toJson(QJsonDocument::Compact).toStdString()
                                                 : std::string{}};
    QPointer<MainWindow> self(this);
    resolver_->resolve(QString::fromStdString(req.url), ctx,
                       [self, prefill = req, json = data, silent, browser](const std::optional<MediaInfo>& info, const QString&) {
                           if (!self) return;
                           DownloadRequest req = prefill;
                           QJsonObject data = json;
                           if (info) {
                               auto target = MediaJob::plannedPath(*info, req, self->settings_);
                               for (const auto& r : self->model_->rows()) {
                                   bool same = !target.empty() && r.rec.request.handler == "media" &&
                                               r.rec.state != State::Completed &&
                                               (r.rec.path == target.string() ||
                                                std::filesystem::path(r.rec.request.dir) / r.rec.request.fileName == target);
                                   if (same) return self->continueMediaDownload(r.rec.id, req);
                               }
                           }
                           if (info) return self->configureMedia(*info, req, data, silent, browser);
                           self->showAddDialog(req, silent, true);
                       });
}

namespace {

// The option to use now for what was chosen before: the same one if it's still offered,
// else the nearest lower quality in the same container. "" = nothing suitable.
std::string resolveOption(const std::vector<MediaOption>& options, const std::string& wanted) {
    if (wanted.empty() || wanted == "auto") return "best";
    for (const auto& o : options)
        if (o.id == wanted) return o.id;
    // "v720-mp4" -> container "mp4", height 720
    auto dash = wanted.find('-');
    if (wanted.size() < 3 || wanted[0] != 'v' || dash == std::string::npos) return {};
    int height = std::atoi(wanted.c_str() + 1);
    std::string container = wanted.substr(dash);
    const MediaOption* best = nullptr;
    for (const auto& o : options)
        if (o.kind == "video" && o.id.size() > container.size() && o.id.compare(o.id.size() - container.size(), container.size(), container) == 0 &&
            o.height <= height && (!best || o.height > best->height))
            best = &o;
    return best ? best->id : std::string{};
}

}  // namespace

void MainWindow::configureMedia(const MediaInfo& info, DownloadRequest req, QJsonObject data, bool silent, bool browser) {
    if (data.take(QStringLiteral("explicit")).toBool()) {  // chosen by the sender
        req.handlerData = QJsonDocument(data).toJson(QJsonDocument::Compact).toStdString();
        return showAddDialog(req, silent, true, browser);
    }
    const std::string site = data.value(QStringLiteral("site")).toString().toStdString();
    const Verdict verdict = habits_.judge({site});
    const auto options = mediaOptions(info);
    const auto tracks = audioTracks(info);
    auto hasAudio = [&](const std::string& lang) {
        return std::any_of(tracks.begin(), tracks.end(), [&](const AudioTrack& t) { return t.language == lang; });
    };
    auto offeredSubs = [&](const std::vector<std::string>& wanted) {
        std::vector<std::string> out;
        for (const auto& l : wanted)
            for (const auto& st : info.subtitles)
                if (sameLanguageTrack(l, st.language)) {
                    out.push_back(st.language);
                    break;
                }
        return out;
    };

    const std::string remembered = verdict.known ? resolveOption(options, verdict.choice.format) : std::string{};
    // From the browser a single click is all: what was chosen last time for the site, else the defaults.
    const bool automatic = settings_.smartDownloads && !silent && (browser || (verdict.confident && !remembered.empty()));

    Choice chosen;
    std::string title = data.value(QStringLiteral("title")).toString().toStdString();
    if (automatic || silent) {
        if (verdict.known) chosen = verdict.choice;
        chosen.format = remembered.empty() ? "best" : remembered;
        if (!hasAudio(chosen.audio)) chosen.audio.clear();
        if (!verdict.known) {  // nothing learned yet: last used subtitles, as before
            chosen.subs = settings_.subtitleLanguages;
            chosen.subFormat = settings_.subtitleFormat;
        }
        chosen.subs = offeredSubs(chosen.subs);
        chosen.renamed = false;
        if (automatic) notifyAuto(QString::fromStdString(title.empty() ? info.title : title));
    } else {
        if (isHidden() || isMinimized()) showNormal();
        MediaDownloadDialog::Defaults d;
        d.title = title.empty() ? info.title : title;
        if (verdict.known) d.preselected = verdict.choice;
        d.subs = verdict.known ? verdict.choice.subs : settings_.subtitleLanguages;
        d.subFormat = verdict.known && !verdict.choice.subFormat.empty() ? verdict.choice.subFormat : settings_.subtitleFormat;
        d.smart = settings_.smartDownloads;
        d.baseFolder = settings_.downloadDir.empty() ? defaultDownloadDir().string() : settings_.downloadDir;
        if (!remembered.empty()) d.preselected.format = remembered;
        d.defaultDir = [this, &info](const std::string& option, const std::string& audio) {
            auto sel = selectMedia(info, option, audio);
            return settings_.dirFor("media." + (sel ? sel->ext : std::string("mp4"))).string();
        };
        MediaDownloadDialog dlg(info, d, this);
        dlg.setRecentFolders(recentFolders());
        dlg.raise();
        dlg.activateWindow();
        if (dlg.exec() != QDialog::Accepted) return;
        chosen.format = dlg.option();
        chosen.audio = dlg.audioLanguage();
        chosen.subs = dlg.subtitleLanguages();
        chosen.subFormat = dlg.subtitleFormat();
        chosen.dir = dlg.dirChanged() ? dlg.dir() : std::string{};
        chosen.renamed = dlg.renamed();
        if (chosen.renamed) title = dlg.title();
        if (!info.subtitles.empty()) rememberSubtitleChoice(chosen.subs, chosen.subFormat);
    }
    chosen.at = QDateTime::currentSecsSinceEpoch();
    if (!silent) {
        habits_.record(site, chosen);
        saveHabits();
    }

    data.insert(QStringLiteral("format"), QString::fromStdString(chosen.format));
    data.insert(QStringLiteral("audio"), QString::fromStdString(chosen.audio));
    QJsonArray subs;
    for (const auto& l : chosen.subs) subs.append(QString::fromStdString(l));
    data.insert(QStringLiteral("subs"), subs);
    data.insert(QStringLiteral("subFormat"), QString::fromStdString(chosen.subFormat.empty() ? "vtt" : chosen.subFormat));
    if (!title.empty()) data.insert(QStringLiteral("title"), QString::fromStdString(title));
    req.handlerData = QJsonDocument(data).toJson(QJsonDocument::Compact).toStdString();
    if (!chosen.dir.empty()) req.dir = chosen.dir;
    showAddDialog(req, silent, true, browser);
}

void MainWindow::saveHabits() { store_->setSetting("habits", habits_.toJson().dump()); }

void MainWindow::setSmart(bool on) {
    if (settings_.smartDownloads == on) return syncSmartUi();
    settings_.smartDownloads = on;
    store_->setSetting("settings", nlohmann::json(settings_).dump());
    syncSmartUi();
}

void MainWindow::syncSmartUi() {
    if (smartBtn_) {
        QSignalBlocker block(smartBtn_);
        smartBtn_->setChecked(settings_.smartDownloads);
        smartBtn_->setText(settings_.smartDownloads ? tr("⚡  Smart downloads: ON") : tr("⚡  Smart downloads: OFF"));
    }
    if (smartAction_) {
        QSignalBlocker block(smartAction_);
        smartAction_->setChecked(settings_.smartDownloads);
    }
}

void MainWindow::notifyAuto(const QString& what) {
    statusBar()->showMessage(tr("Started automatically: %1").arg(what), 8000);
    if (tray_ && !isVisible()) tray_->showMessage(tr("Download started"), what, QSystemTrayIcon::Information, 3000);
}

// The same video again (fresh links from the browser): continue the unfinished download,
// with the newest choices (quality, audio, subtitles) and the new links and cookies.
void MainWindow::continueMediaDownload(DownloadId id, const DownloadRequest& fresh) {
    Row* r = model_->find(id);
    if (!r) return;
    if (ExternalJob* job = jobs_.take(id)) {  // its stream URLs are the expired ones
        job->remove(false);
        delete job;
    }
    auto merged = QJsonDocument::fromJson(QByteArray::fromStdString(r->rec.request.handlerData)).object();
    const auto now = QJsonDocument::fromJson(QByteArray::fromStdString(fresh.handlerData)).object();
    for (auto it = now.begin(); it != now.end(); ++it) merged.insert(it.key(), it.value());
    r->rec.request.url = fresh.url;
    r->rec.request.referrer = fresh.referrer;
    r->rec.request.userAgent = fresh.userAgent;
    r->rec.request.handlerData = QJsonDocument(merged).toJson(QJsonDocument::Compact).toStdString();
    r->rec.error.clear();
    persist(*r);
    statusBar()->showMessage(tr("Continuing %1 with fresh links").arg(QString::fromStdString(r->info.fileName)), 10000);
    resumeDownload(id);
}

ExternalJob* MainWindow::externalJob(const Row& row) {
    const auto& handler = row.rec.request.handler;
    if (handler != "ytdlp" && handler != "media") return nullptr;
    auto*& job = jobs_[row.rec.id];
    if (!job) {
        DownloadRequest req = row.rec.request;
        req.id = row.rec.id;
        if (handler == "media") {
            job = new MediaJob(req, *engine_, *resolver_, settings_, this);
        } else {
            QString dir = QString::fromStdString(req.dir.empty() ? settings_.dirFor("video.mp4").string() : req.dir);
            job = new YtdlpJob(req, dir, settings_.speedLimit, {QStringLiteral("-N"), QString::number(settings_.connections)}, this);
        }
        connect(job, &ExternalJob::updated, this, &MainWindow::onEngineEvent);
    }
    return job;
}

QJsonObject MainWindow::formatsReply(const std::optional<MediaInfo>& info, const QString& error) const {
    if (!info) return {{"ok", false}, {"error", error}};
    QJsonArray options;
    for (const auto& o : mediaOptions(*info))
        options.append(QJsonObject{{"id", QString::fromStdString(o.id)},
                                   {"label", QString::fromStdString(o.label)},
                                   {"kind", QString::fromStdString(o.kind)},
                                   {"size", double(o.size)}});
    // Audio languages (only when there's a choice) and subtitles, preselected like the
    // GUI's tracks dialog would; the menu sends its choice back with "add".
    QJsonArray audio, subs;
    auto tracks = audioTracks(*info);
    std::string preferred = preferredAudioLanguage(tracks);
    for (std::size_t k = 0; tracks.size() > 1 && k < tracks.size(); ++k)
        audio.append(QJsonObject{{"id", QString::fromStdString(tracks[k].language)},
                                 {"label", languageName(tracks[k].language, tracks[k].note)},
                                 {"selected", preferred.empty() ? k == 0 : tracks[k].language == preferred}});
    for (const auto& st : info->subtitles) {
        bool remembered = std::any_of(settings_.subtitleLanguages.begin(), settings_.subtitleLanguages.end(),
                                      [&](const std::string& l) { return sameLanguageTrack(l, st.language); });
        subs.append(QJsonObject{{"id", QString::fromStdString(st.language)},
                                {"label", st.name.empty() ? languageName(st.language) : QString::fromStdString(st.name)},
                                {"selected", remembered}});
    }
    return {{"ok", true},
            {"title", QString::fromStdString(info->title)},
            {"duration", info->duration},
            {"options", options},
            {"audio", audio},
            {"subtitles", subs},
            {"subtitleFormat", QString::fromStdString(settings_.subtitleFormat)}};
}

void MainWindow::pauseDownload(DownloadId id) {
    Row* r = model_->find(id);
    if (!r) return;
    if (ExternalJob* job = externalJob(*r)) job->stop();
    else engine_->pause(id);
}

void MainWindow::resumeDownload(DownloadId id) {
    Row* r = model_->find(id);
    if (!r || r->info.state == State::Completed) return;
    if (ExternalJob* job = externalJob(*r)) job->start();
    else engine_->resume(id);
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
    for (auto id : ids) {
        Row* r = model_->find(id);
        if (!r) continue;
        if (deleteFiles && r->rec.state == State::Completed && !r->rec.path.empty())
            QFile::remove(QString::fromStdString(r->rec.path));  // not in the engine any more
        if (!r->rec.request.handler.empty()) {
            if (ExternalJob* job = jobs_.take(id)) {
                job->remove(deleteFiles);
                delete job;
            }
        } else {
            engine_->remove(id, deleteFiles);
        }
        store_->remove(id);
        if (auto dlg = progress_.take(id)) dlg->close();
        model_->removeId(id);
    }
}

void MainWindow::openProgress(DownloadId id) {
    if (auto dlg = progress_.value(id)) {
        dlg->raise();
        dlg->activateWindow();
        return;
    }
    auto* dlg = new ProgressDialog(id, this);
    connect(dlg, &ProgressDialog::pauseRequested, this, [this](DownloadId i) { pauseDownload(i); });
    connect(dlg, &ProgressDialog::resumeRequested, this, [this](DownloadId i) { resumeDownload(i); });
    progress_[id] = dlg;
    if (auto* r = model_->find(id)) dlg->update(r->info);
    dlg->show();
}

void MainWindow::openSettings(int page) {
    SettingsDialog dlg(settings_, this);
    dlg.showPage(SettingsDialog::Page(page));
    if (dlg.exec() != QDialog::Accepted) return;
    settings_ = dlg.settings();
    store_->setSetting("settings", nlohmann::json(settings_).dump());
    if (dlg.forgetHabits()) {
        habits_ = Habits{};
        saveHabits();
    }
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
        m.addAction(tr("Open folder"), this,
                    [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath())); });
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

void MainWindow::handleMessage(const QJsonObject& msg) {
    auto type = msg.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("show")) {
        showNormal();
        raise();
        activateWindow();
        return;
    }
    if (type != QStringLiteral("add")) return;
    DownloadRequest r;
    auto str = [&](const char* k) { return msg.value(QLatin1String(k)).toString().toStdString(); };
    r.url = str("url");
    r.referrer = str("referrer");
    // Normal downloads: "a=b; c=d". Media pages: the browser's cookie list for yt-dlp.
    QJsonValue cookies = msg.value(QStringLiteral("cookies"));
    if (cookies.isString()) r.cookies = cookies.toString().toStdString();
    r.userAgent = str("userAgent");
    r.fileName = sanitizeFileName(str("fileName"));
    auto handler = str("handler");
    r.handler = handler == "ytdlp" || handler == "media" ? handler : "";
    if (r.handler == "media") {
        // The extension doesn't pick a quality or tracks: the app decides (see configureMedia).
        // `site` identifies where the video is from, for what fdl has learned about it.
        std::string page = str("pageUrl");
        if (page.empty()) page = r.referrer;
        if (page.empty()) page = r.url;
        QJsonObject data{{"format", msg.value(QStringLiteral("format")).toString(QStringLiteral("auto"))},
                         {"title", msg.value(QStringLiteral("title")).toString()},
                         {"site", QString::fromStdString(Habits::siteKey(page))},
                         {"cookies", cookies.isArray() ? cookies : QJsonArray{}}};
        // A sender that names the format (scripts, the CLI) has decided: no questions, no learning.
        const QString format = data.value(QStringLiteral("format")).toString();
        if (!format.isEmpty() && format != QStringLiteral("auto")) {
            data.insert(QStringLiteral("explicit"), true);
            for (const auto& key : {QStringLiteral("audio"), QStringLiteral("subs"), QStringLiteral("subFormat")})
                if (msg.contains(key)) data.insert(key, msg.value(key));
            if (msg.contains(QStringLiteral("subs"))) {
                std::vector<std::string> langs;
                for (const auto& l : msg.value(QStringLiteral("subs")).toArray()) langs.push_back(l.toString().toStdString());
                rememberSubtitleChoice(langs, msg.value(QStringLiteral("subFormat")).toString(QStringLiteral("vtt")).toStdString());
            }
        }
        r.handlerData = QJsonDocument(data).toJson(QJsonDocument::Compact).toStdString();
    }
    for (const auto& h : msg.value(QStringLiteral("headers")).toArray()) r.headers.push_back(h.toString().toStdString());
    if (r.url.empty()) return;
    showAddDialog(r, msg.value(QStringLiteral("silent")).toBool(), false, str("source") == "browser");
}

void MainWindow::listen(QLocalServer* server) {
    connect(server, &QLocalServer::newConnection, this, [this, server] {
        while (QLocalSocket* sock = server->nextPendingConnection()) {
            connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
            connect(sock, &QLocalSocket::readyRead, this, [this, sock] {
                while (sock->canReadLine()) {
                    auto line = sock->readLine(1 << 20);
                    auto doc = QJsonDocument::fromJson(line);
                    auto type = doc.object().value(QStringLiteral("type")).toString();
                    auto o = doc.object();
                    auto session = [&o] {  // the browser session the page was opened in
                        return MediaResolver::Context{
                            o.value(QStringLiteral("referrer")).toString().toStdString(),
                            o.value(QStringLiteral("userAgent")).toString().toStdString(),
                            o.value(QStringLiteral("cookies")).isArray()
                                ? QJsonDocument(o.value(QStringLiteral("cookies")).toArray()).toJson(QJsonDocument::Compact).toStdString()
                                : std::string{}};
                    };
                    if (type == QStringLiteral("smart")) {  // the extension's switch
                        if (o.contains(QStringLiteral("value"))) setSmart(o.value(QStringLiteral("value")).toBool());
                        sock->write(QJsonDocument(QJsonObject{{"ok", true}, {"value", settings_.smartDownloads}}).toJson(QJsonDocument::Compact) + '\n');
                        sock->flush();
                        continue;
                    }
                    if (type == QStringLiteral("prefetch")) {
                        // The browser saw a video: look its formats up now, so the menu opens at once.
                        resolver_->prefetch(o.value(QStringLiteral("url")).toString(), session());
                        sock->write(QJsonDocument(QJsonObject{{"ok", true}}).toJson(QJsonDocument::Compact) + '\n');
                        sock->flush();
                        continue;
                    }
                    if (type == QStringLiteral("formats")) {
                        // Slow (yt-dlp) unless prefetched: answer asynchronously on the same socket.
                        QPointer<QLocalSocket> s(sock);
                        resolver_->resolve(o.value(QStringLiteral("url")).toString(), session(),
                                           [this, s](const std::optional<MediaInfo>& info, const QString& err) {
                                               if (!s) return;
                                               s->write(QJsonDocument(formatsReply(info, err)).toJson(QJsonDocument::Compact) + '\n');
                                               s->flush();
                                           });
                        continue;
                    }
                    QJsonObject reply{{"ok", true}};
                    auto handler = doc.object().value(QStringLiteral("handler")).toString();
                    if ((handler == QStringLiteral("ytdlp") || handler == QStringLiteral("media")) &&
                        YtdlpJob::executable().isEmpty())
                        reply = {{"ok", false},
                                 {"error", "yt-dlp is not installed; fdl needs it for streaming players"}};
                    sock->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
                    if (!reply.value(QStringLiteral("ok")).toBool()) continue;
                    sock->flush();
                    // Defer: handleMessage may open a modal dialog.
                    if (doc.isObject())
                        QTimer::singleShot(0, this, [this, obj = doc.object()] { handleMessage(obj); });
                }
            });
        }
    });
}

void MainWindow::closeEvent(QCloseEvent* e) {
    if (!quitting_ && tray_ && tray_->isVisible()) {
        hide();  // keep running in the tray
        e->ignore();
        return;
    }
    e->accept();
}

void MainWindow::quit() {
    quitting_ = true;
    close();
    qApp->quit();
}

}  // namespace fdl

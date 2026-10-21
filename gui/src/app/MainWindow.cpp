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
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QTableView>
#include <QTimer>
#include <QToolBar>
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
#include "fdl/gui/dialogs/MediaTracksDialog.hpp"
#include "fdl/gui/media/MediaResolver.hpp"
#include "fdl/gui/media/YtdlpJob.hpp"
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

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
        auto idx = sourceModel()->index(row, 0, parent);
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
    QString cat_;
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
    resize(1000, 560);
    auto* st = style();

    auto* tb = addToolBar(tr("Main"));
    tb->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    tb->setMovable(false);
    auto icon = [&](const char* theme, QStyle::StandardPixmap fallback) {
        return QIcon::fromTheme(QString::fromLatin1(theme), st->standardIcon(fallback));
    };
    tb->addAction(icon("list-add", QStyle::SP_FileDialogNewFolder), tr("Add URL"), this, [this] {
        DownloadRequest r;
        QString clip = QApplication::clipboard()->text().trimmed();
        if (QUrl(clip, QUrl::StrictMode).scheme().startsWith(QStringLiteral("http")) ||
            clip.startsWith(QStringLiteral("ftp://")))
            r.url = clip.toStdString();
        showAddDialog(r);
    });
    tb->addAction(icon("media-playback-start", QStyle::SP_MediaPlay), tr("Resume"), this, [this] {
        for (auto id : selectedIds()) resumeDownload(id);
    });
    tb->addAction(icon("media-playback-pause", QStyle::SP_MediaPause), tr("Stop"), this, [this] {
        for (auto id : selectedIds()) pauseDownload(id);
    });
    tb->addAction(icon("media-playback-stop", QStyle::SP_MediaStop), tr("Stop all"), this, [this] {
        for (const auto& r : model_->rows()) pauseDownload(r.rec.id);
    });
    tb->addAction(icon("edit-delete", QStyle::SP_TrashIcon), tr("Delete"), this, [this] { removeSelected(false); });
    tb->addAction(icon("edit-clear", QStyle::SP_DialogResetButton), tr("Clean up"), this, &MainWindow::cleanUpLeftovers);
    tb->addSeparator();
    tb->addAction(icon("preferences-system", QStyle::SP_FileDialogDetailedView), tr("Options"), this,
                  [this] { openSettings(SettingsDialog::General); });
    tb->addAction(icon("appointment-new", QStyle::SP_BrowserReload), tr("Scheduler"), this,
                  [this] { openSettings(SettingsDialog::Scheduler); });

    tree_ = new QTreeWidget;
    tree_->setHeaderHidden(true);
    tree_->setMaximumWidth(240);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* it) {
        if (!it) return;
        filter_->set(CategoryFilter::Kind(it->data(0, kKindRole).toInt()), it->data(0, Qt::UserRole + 2).toString());
    });

    filter_ = new CategoryFilter(this);
    filter_->setSourceModel(model_);
    filter_->setDynamicSortFilter(false);  // don't reshuffle rows on every progress tick
    view_ = new QTableView;
    view_->setModel(filter_);
    view_->setItemDelegateForColumn(DownloadModel::Progress, new ProgressDelegate(view_));
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view_->setSortingEnabled(true);
    view_->sortByColumn(DownloadModel::Added, Qt::AscendingOrder);
    view_->verticalHeader()->hide();
    view_->setShowGrid(false);
    view_->setAlternatingRowColors(true);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    auto* hh = view_->horizontalHeader();
    hh->setSectionResizeMode(DownloadModel::Name, QHeaderView::Stretch);
    hh->resizeSection(DownloadModel::Progress, 140);
    hh->resizeSection(DownloadModel::Status, 200);
    connect(view_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
        auto id = idx.data(DownloadModel::IdRole).toLongLong();
        auto* r = model_->find(id);
        if (r && r->info.state == State::Completed)
            QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(r->info.path)));
        else
            openProgress(id);
    });
    connect(view_, &QTableView::customContextMenuRequested, this, &MainWindow::contextMenu);

    auto* split = new QSplitter;
    split->addWidget(tree_);
    split->addWidget(view_);
    split->setStretchFactor(1, 1);
    setCentralWidget(split);

    status_ = new QLabel(tr("Idle"));
    statusBar()->addPermanentWidget(status_);
    rebuildCategoryTree();

    connect(model_, &DownloadModel::rowChanged, this, [this](DownloadId id) {
        if (auto dlg = progress_.value(id))
            if (auto* r = model_->find(id)) dlg->update(r->info);
    });
}

void MainWindow::rebuildCategoryTree() {
    tree_->clear();
    auto add = [&](QTreeWidgetItem* parent, const QString& name, CategoryFilter::Kind k, const QString& cat = {}) {
        auto* it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        it->setText(0, name);
        it->setData(0, kKindRole, int(k));
        it->setData(0, Qt::UserRole + 2, cat);
        it->setIcon(0, style()->standardIcon(QStyle::SP_DirIcon));
        return it;
    };
    auto* all = add(nullptr, tr("All downloads"), CategoryFilter::All);
    for (const auto& c : settings_.categories)
        add(all, QString::fromStdString(c.name), CategoryFilter::Category, QString::fromStdString(c.name));
    add(nullptr, tr("Unfinished"), CategoryFilter::Unfinished);
    add(nullptr, tr("Finished"), CategoryFilter::Finished);
    add(nullptr, tr("Queued"), CategoryFilter::Queued);
    tree_->expandAll();
    tree_->setCurrentItem(all);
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

void MainWindow::showAddDialog(const DownloadRequest& prefill, bool silent, bool mediaPrepared) {
    DownloadRequest req = prefill;
    bool start = true;
    bool external = !req.handler.empty();
    if (req.handler == "ytdlp") {
        req.dir = settings_.dirFor("video.mp4").string();  // the Video category folder
    } else if (external) {
        // media: the job picks Video/Music once it knows the format
        if (req.handler == "media" && !mediaPrepared) return prepareMediaAdd(req, silent);
    } else if (!silent) {
        if (isHidden() || isMinimized()) showNormal();
        AddDownloadDialog dlg(settings_, prefill, this);
        dlg.raise();
        dlg.activateWindow();
        if (dlg.exec() != QDialog::Accepted) return;
        req = dlg.request();
        start = dlg.startNow();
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
void MainWindow::prepareMediaAdd(const DownloadRequest& req, bool silent) {
    auto data = QJsonDocument::fromJson(QByteArray::fromStdString(req.handlerData)).object();
    bool chosen = data.contains(QStringLiteral("audio")) || data.contains(QStringLiteral("subs"));
    QJsonValue cookies = data.value(QStringLiteral("cookies"));
    MediaResolver::Context ctx{req.referrer, req.userAgent,
                               cookies.isArray() ? QJsonDocument(cookies.toArray()).toJson(QJsonDocument::Compact).toStdString()
                                                 : std::string{}};
    QPointer<MainWindow> self(this);
    resolver_->resolve(QString::fromStdString(req.url), ctx,
                       [self, prefill = req, json = data, silent, chosen](const std::optional<MediaInfo>& info, const QString&) {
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
                           if (info && !silent && !chosen && MediaTracksDialog::hasChoice(*info)) {
                               if (self->isHidden() || self->isMinimized()) self->showNormal();
                               MediaTracksDialog dlg(*info, self->settings_.subtitleLanguages,
                                                     self->settings_.subtitleFormat, self);
                               dlg.raise();
                               dlg.activateWindow();
                               if (dlg.exec() != QDialog::Accepted) return;
                               data.insert(QStringLiteral("audio"), QString::fromStdString(dlg.audioLanguage()));
                               QJsonArray subs;
                               for (const auto& l : dlg.subtitleLanguages()) subs.append(QString::fromStdString(l));
                               data.insert(QStringLiteral("subs"), subs);
                               data.insert(QStringLiteral("subFormat"), QString::fromStdString(dlg.subtitleFormat()));
                               req.handlerData = QJsonDocument(data).toJson(QJsonDocument::Compact).toStdString();
                               if (!info->subtitles.empty()) self->rememberSubtitleChoice(dlg.subtitleLanguages(), dlg.subtitleFormat());
                           }
                           self->showAddDialog(req, silent, true);
                       });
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
    for (const auto& idx : view_->selectionModel()->selectedRows())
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
    applySettings();
    rebuildCategoryTree();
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
        QJsonObject data{{"format", msg.value(QStringLiteral("format")).toString(QStringLiteral("best"))},
                         {"title", msg.value(QStringLiteral("title")).toString()},
                         {"cookies", cookies.isArray() ? cookies : QJsonArray{}}};
        for (const auto& key : {QStringLiteral("audio"), QStringLiteral("subs"), QStringLiteral("subFormat")})
            if (msg.contains(key)) data.insert(key, msg.value(key));  // chosen in the browser: don't ask
        if (msg.contains(QStringLiteral("subs"))) {  // only sent when the video offered subtitles
            std::vector<std::string> langs;
            for (const auto& l : msg.value(QStringLiteral("subs")).toArray()) langs.push_back(l.toString().toStdString());
            rememberSubtitleChoice(langs, msg.value(QStringLiteral("subFormat")).toString(QStringLiteral("vtt")).toStdString());
        }
        r.handlerData = QJsonDocument(data).toJson(QJsonDocument::Compact).toStdString();
    }
    for (const auto& h : msg.value(QStringLiteral("headers")).toArray()) r.headers.push_back(h.toString().toStdString());
    if (r.url.empty()) return;
    showAddDialog(r, msg.value(QStringLiteral("silent")).toBool());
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

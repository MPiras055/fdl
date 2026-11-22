#pragma once
#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QStringList>

#include <memory>

#include "fdl/engine/Engine.hpp"
#include "fdl/media/Media.hpp"
#include "fdl/model/Habits.hpp"
#include "fdl/storage/Store.hpp"

class QJsonObject;
class QLabel;
class QLocalServer;
class QSortFilterProxyModel;
class QAction;
class QLineEdit;
class QListView;
class QPushButton;
class QSystemTrayIcon;
class QTreeWidget;

namespace fdl {

class ClipboardWatcher;
class DownloadModel;
class ProgressDialog;
class ExternalJob;
class MediaResolver;
class CategoryFilter;
struct Row;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(std::unique_ptr<Store> store, QWidget* parent = nullptr);
    ~MainWindow() override;

    // Handles one IPC message (from a second instance or fdl-host).
    void handleMessage(const QJsonObject& msg);
    void listen(QLocalServer* server);
    // `mediaPrepared`: a video page already looked up (see prepareMediaAdd).
    // `browser`: a click in the browser extension - with smart downloads on, no questions.
    void showAddDialog(const DownloadRequest& prefill, bool silent = false, bool mediaPrepared = false, bool browser = false);
    void prepareMediaAdd(const DownloadRequest& req, bool silent, bool browser = false);
    // Decides how a looked-up video is downloaded: by itself when smart downloads know what
    // to do, else by asking in one dialog. Then adds it.
    void configureMedia(const MediaInfo& info, DownloadRequest req, QJsonObject data, bool silent, bool browser = false);
    void setSmart(bool on);
    void continueMediaDownload(DownloadId id, const DownloadRequest& fresh);
    void cleanUpLeftovers();
    void rememberSubtitleChoice(const std::vector<std::string>& languages, const std::string& format);

protected:
    void closeEvent(QCloseEvent* e) override;

private:
    void buildUi();
    void buildTray();
    void rebuildCategoryTree();
    void updateCounts();
    QStringList recentFolders() const;
    void updateEmptyState();
    void saveHabits();
    void syncSmartUi();
    void notifyAuto(const QString& what);
    void applySettings();
    void onEngineEvent(const DownloadInfo& info);
    void persist(const Row& row);
    QList<DownloadId> selectedIds() const;
    void removeSelected(bool deleteFiles);
    void pauseDownload(DownloadId id);
    void resumeDownload(DownloadId id);
    ExternalJob* externalJob(const Row& row);
    QJsonObject formatsReply(const std::optional<MediaInfo>& info, const QString& error) const;
    void openProgress(DownloadId id);
    void openSettings(int page);
    void contextMenu(const QPoint& pos);
    void quit();

    std::unique_ptr<Store> store_;
    Settings settings_;
    std::unique_ptr<Engine> engine_;
    DownloadModel* model_ = nullptr;
    CategoryFilter* filter_ = nullptr;
    QListView* view_ = nullptr;
    QLabel* empty_ = nullptr;
    QLineEdit* search_ = nullptr;
    QPushButton* smartBtn_ = nullptr;
    QAction* smartAction_ = nullptr;
    Habits habits_;
    QTreeWidget* tree_ = nullptr;
    QLabel* status_ = nullptr;
    QSystemTrayIcon* tray_ = nullptr;
    ClipboardWatcher* clipboard_ = nullptr;
    QHash<DownloadId, QPointer<ProgressDialog>> progress_;
    QHash<DownloadId, ExternalJob*> jobs_;  // yt-dlp / media downloads
    MediaResolver* resolver_ = nullptr;
    bool quitting_ = false;
    int ticks_ = 0;
};

}  // namespace fdl

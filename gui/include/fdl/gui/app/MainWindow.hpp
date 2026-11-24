#pragma once
#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QStringList>

#include <deque>
#include <vector>
#include <memory>

#include <nlohmann/json.hpp>

#include "fdl/model/Download.hpp"
#include "fdl/model/Settings.hpp"

class QLabel;
class QSortFilterProxyModel;
class QAction;
class QLineEdit;
class QListView;
class QPushButton;
class QSystemTrayIcon;
class QTreeWidget;
class QToolButton;
class QSplitter;

namespace fdl {

class Client;
class ClipboardWatcher;
class DownloadModel;
class ProgressDialog;
class CategoryFilter;
class DetailPane;
class SpeedCard;
struct Row;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    // The window shows what the daemon (behind `client`) tells it and sends it commands.
    // `helper`: started only to ask a question for the daemon; it quits when it is done.
    MainWindow(Client& client, bool helper, QWidget* parent = nullptr);
    ~MainWindow() override;

    void showAndRaise();
    // A question from the daemon: a download it needs details for (kind "file" or "media").
    void handleAsk(const nlohmann::json& question);
    // The Add dialog: for a link typed or pasted here.
    void showAddDialog(const DownloadRequest& prefill);
    void cleanUpLeftovers();
    // Developer tool (`--screenshot`): <base>-main.png, and <base>-progress.png of the first running download.
    void saveScreenshots(const QString& base);

protected:
    void closeEvent(QCloseEvent* e) override;

private:
    void buildUi();
    void buildTray();
    void rebuildCategoryTree();
    void updateCounts();
    void updateDisk();
    void showDetail();
    QStringList recentFolders() const;
    void updateEmptyState();
    void syncSmartUi();
    void applySettings();
    void onRow(const Row& row);
    void onNotice(const QString& title, const QString& text, bool warning);
    void askFile(const nlohmann::json& question);
    void askMedia(const nlohmann::json& question);
    QList<DownloadId> selectedIds() const;
    void removeSelected(bool deleteFiles);
    void pauseDownload(DownloadId id);
    void resumeDownload(DownloadId id);
    void openProgress(DownloadId id);
    void openSettings(int page);
    void contextMenu(const QPoint& pos);
    void quit();
    void watchOpenDialogs();

    Client& client_;
    Settings settings_;
    DownloadModel* model_ = nullptr;
    CategoryFilter* filter_ = nullptr;
    QListView* view_ = nullptr;
    QLabel* empty_ = nullptr;
    QLineEdit* search_ = nullptr;
    QPushButton* smartBtn_ = nullptr;
    QAction* smartAction_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel *title_ = nullptr, *subtitle_ = nullptr, *disk_ = nullptr, *engine_ = nullptr;
    std::vector<QPushButton*> chips_;
    SpeedCard* speedCard_ = nullptr;
    QToolButton* themeBtn_ = nullptr;
    QSplitter* split_ = nullptr;
    DetailPane* detail_ = nullptr;
    QSystemTrayIcon* tray_ = nullptr;
    ClipboardWatcher* clipboard_ = nullptr;
    QHash<DownloadId, QPointer<ProgressDialog>> progress_;
    bool quitting_ = false;
    bool helper_ = false;
    bool asking_ = false;
    std::deque<nlohmann::json> asks_;
};

}  // namespace fdl

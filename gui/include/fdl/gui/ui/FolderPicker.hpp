#pragma once
#include <QStringList>
#include <QWidget>

class QLineEdit;
class QMenu;
class QToolButton;

namespace fdl {

// "Save to": an editable path with a drop-down menu of where downloads usually go.
//   * the default download folder, then its sub-folders as nested sub-menus (read lazily,
//     one level when a menu opens, so a deep tree costs nothing until you look into it);
//   * folders used recently;
//   * Browse… and New folder… (inside the current path).
// Choosing "Use this folder" at any level puts that path in the line edit.
class FolderPicker : public QWidget {
    Q_OBJECT
public:
    explicit FolderPicker(const QString& baseFolder, QWidget* parent = nullptr);

    QLineEdit* edit() const { return edit_; }
    QString path() const;
    void setPath(const QString& path);          // programmatic: no chosen() signal
    void setBaseFolder(const QString& base) { base_ = base; }
    void setRecentFolders(const QStringList& folders) { recents_ = folders; }

signals:
    void chosen(const QString& path);           // the user picked a folder from the menu / browser

private:
    void buildMenu();
    void fillSubfolders(QMenu* menu, const QString& dir, int depth);
    void choose(const QString& path);
    void browse();
    void newFolder();

    QString base_;
    QStringList recents_;
    QLineEdit* edit_;
    QToolButton* menuButton_;
    QMenu* menu_;
};

}  // namespace fdl

#include "fdl/gui/ui/FolderPicker.hpp"

#include <QAction>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QToolButton>

namespace fdl {

namespace {
constexpr int kMaxPerLevel = 80;  // a folder with thousands of sub-folders must not build a giant menu
constexpr int kMaxDepth = 8;

QString shortName(const QString& dir) {
    QString n = QFileInfo(dir).fileName();
    return n.isEmpty() ? dir : n;
}
}  // namespace

FolderPicker::FolderPicker(const QString& baseFolder, QWidget* parent) : QWidget(parent), base_(baseFolder) {
    edit_ = new QLineEdit;
    menuButton_ = new QToolButton;
    menuButton_->setText(QStringLiteral("▾"));
    menuButton_->setToolTip(tr("Default folder, its sub-folders and recent folders"));
    menuButton_->setPopupMode(QToolButton::InstantPopup);
    menu_ = new QMenu(menuButton_);
    menuButton_->setMenu(menu_);
    connect(menu_, &QMenu::aboutToShow, this, &FolderPicker::buildMenu);

    auto* browse = new QToolButton;
    browse->setText(QStringLiteral("…"));
    browse->setToolTip(tr("Browse…"));
    connect(browse, &QToolButton::clicked, this, &FolderPicker::browse);

    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(6);
    lay->addWidget(edit_, 1);
    lay->addWidget(menuButton_);
    lay->addWidget(browse);
}

QString FolderPicker::path() const { return edit_->text().trimmed(); }
void FolderPicker::setPath(const QString& path) { edit_->setText(path); }

void FolderPicker::choose(const QString& path) {
    edit_->setText(path);
    emit chosen(path);
}

void FolderPicker::browse() {
    QString start = path().isEmpty() ? base_ : path();
    QString d = QFileDialog::getExistingDirectory(this, tr("Save to"), start);
    if (!d.isEmpty()) choose(d);
}

void FolderPicker::newFolder() {
    QString parent = path().isEmpty() ? base_ : path();
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("New folder"), tr("Create a folder inside\n%1").arg(parent),
                                         QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty()) return;
    if (name.contains('/') || name.contains('\\') || name == QStringLiteral(".") || name == QStringLiteral("..")) {
        QMessageBox::warning(this, tr("New folder"), tr("A folder name can't contain slashes."));
        return;
    }
    QString full = QDir(parent).filePath(name);
    if (!QDir().mkpath(full)) {
        QMessageBox::warning(this, tr("New folder"), tr("Cannot create %1").arg(full));
        return;
    }
    choose(full);
}

// One level of sub-folders under `dir`; a folder that has sub-folders itself becomes a
// sub-menu (filled when it opens) whose first entry selects that folder.
void FolderPicker::fillSubfolders(QMenu* menu, const QString& dir, int depth) {
    QDir d(dir);
    const QStringList subs = d.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name | QDir::IgnoreCase);
    int shown = 0;
    for (const QString& name : subs) {
        if (name.startsWith('.')) continue;  // hidden
        if (++shown > kMaxPerLevel) {
            menu->addAction(tr("… %1 more").arg(subs.size() - kMaxPerLevel))->setEnabled(false);
            break;
        }
        QString full = d.filePath(name);
        bool hasChildren = depth < kMaxDepth && !QDir(full).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks).isEmpty();
        if (!hasChildren) {
            menu->addAction(name, this, [this, full] { choose(full); });
            continue;
        }
        auto* sub = menu->addMenu(name);
        connect(sub, &QMenu::aboutToShow, this, [this, sub, full, depth] {
            if (!sub->isEmpty()) return;  // already read
            sub->addAction(tr("✓  Use this folder"), this, [this, full] { choose(full); });
            sub->addSeparator();
            fillSubfolders(sub, full, depth + 1);
        });
    }
}

void FolderPicker::buildMenu() {
    menu_->clear();
    if (!base_.isEmpty()) {
        QAction* def = menu_->addAction(tr("Default folder  –  %1").arg(shortName(base_)), this, [this] { choose(base_); });
        def->setToolTip(base_);
        QDir().mkpath(base_);  // so its sub-folders can be listed even on a fresh install
        if (!QDir(base_).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()) {
            menu_->addSeparator();
            fillSubfolders(menu_, base_, 0);
        }
    }
    QStringList recents;
    for (const QString& r : recents_)
        if (r != base_ && !r.isEmpty() && QFileInfo(r).isDir() && !recents.contains(r)) recents << r;
    if (!recents.isEmpty()) {
        menu_->addSeparator();
        auto* rec = menu_->addMenu(tr("Recent folders"));
        for (const QString& r : recents.mid(0, 10)) rec->addAction(r, this, [this, r] { choose(r); });
    }
    menu_->addSeparator();
    menu_->addAction(tr("New folder…"), this, &FolderPicker::newFolder);
    menu_->addAction(tr("Browse…"), this, &FolderPicker::browse);
}

}  // namespace fdl

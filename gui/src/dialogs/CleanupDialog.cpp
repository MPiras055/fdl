#include "fdl/gui/dialogs/CleanupDialog.hpp"

#include <QDialogButtonBox>
#include <QFile>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "fdl/gui/app/Format.hpp"
#include "fdl/gui/ui/DialogKit.hpp"

namespace fdl {

CleanupDialog::CleanupDialog(std::vector<Leftover> items, QWidget* parent) : QDialog(parent), items_(std::move(items)) {
    setWindowTitle(tr("Clean up leftovers"));
    resize(760, 420);
    list_ = new QTreeWidget;
    list_->setRootIsDecorated(false);
    list_->setHeaderLabels({tr("Name"), tr("Kind"), tr("Size"), tr("Folder")});
    for (std::size_t k = 0; k < items_.size(); ++k) {
        const auto& l = items_[k];
        auto* it = new QTreeWidgetItem(list_, {QString::fromStdString(l.path.filename().string()), tr(l.kind.c_str()),
                                               humanSize(double(l.size)), QString::fromStdString(l.path.parent_path().string())});
        it->setData(0, Qt::UserRole, qulonglong(k));
        it->setCheckState(0, Qt::Checked);
    }
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < 4; ++c) list_->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    total_ = new QLabel;

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* trash = buttons->addButton(tr("Move to trash"), QDialogButtonBox::AcceptRole);
    trash->setEnabled(!items_.empty());
    connect(trash, &QPushButton::clicked, this, &CleanupDialog::moveToTrash);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(list_, &QTreeWidget::itemChanged, this, &CleanupDialog::updateTotal);

    stylePrimary(buttons, trash);
    total_->setProperty("subtle", true);
    list_->setAlternatingRowColors(false);
    auto* lay = dialogLayout(this);
    lay->addWidget(dialogHeader(Icon::Trash, tr("Clean up leftovers"),
                                tr("Pieces of interrupted downloads that no download in the list will use again. "
                                   "Checked items are moved to the trash.")));
    lay->addWidget(list_, 1);
    lay->addWidget(total_);
    lay->addWidget(buttons);
    updateTotal();
}

void CleanupDialog::updateTotal() {
    std::int64_t bytes = 0;
    int n = 0;
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        auto* it = list_->topLevelItem(i);
        if (it->checkState(0) != Qt::Checked) continue;
        bytes += items_[it->data(0, Qt::UserRole).toULongLong()].size;
        ++n;
    }
    total_->setText(items_.empty() ? tr("Nothing to clean up.")
                                   : tr("%n item(s) selected, %1", "", n).arg(humanSize(double(bytes))));
}

void CleanupDialog::moveToTrash() {
    QStringList failed;
    for (int i = list_->topLevelItemCount() - 1; i >= 0; --i) {
        auto* it = list_->topLevelItem(i);
        if (it->checkState(0) != Qt::Checked) continue;
        QString path = QString::fromStdString(items_[it->data(0, Qt::UserRole).toULongLong()].path.string());
        if (QFile::moveToTrash(path)) delete it;
        else failed << path;
    }
    if (!failed.isEmpty())
        QMessageBox::warning(this, windowTitle(), tr("Could not move to the trash:\n%1").arg(failed.join(u'\n')));
    else
        accept();
}

}  // namespace fdl

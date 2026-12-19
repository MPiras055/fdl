#include "fdl/gui/dialogs/PlaylistDialog.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>

#include "fdl/gui/ui/DialogKit.hpp"

namespace fdl {

namespace {
QString clock(double seconds) {
    const int s = static_cast<int>(seconds);
    if (s <= 0) return {};
    return s >= 3600 ? QStringLiteral("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'))
                     : QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}
}  // namespace

PlaylistDialog::PlaylistDialog(const nlohmann::json& q, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Download playlist"));
    resize(600, 560);
    const auto& entries = q.at("entries");
    auto* lay = dialogLayout(this);
    lay->addWidget(dialogHeader(Icon::Film, QString::fromStdString(q.value("title", std::string{})).isEmpty()
                                               ? tr("Playlist")
                                               : QString::fromStdString(q.value("title", std::string{})),
                                tr("%n video(s). Each one becomes its own download, so one that fails doesn't stop the rest.", "",
                                   static_cast<int>(entries.size()))));

    filter_ = new QLineEdit;
    filter_->setPlaceholderText(tr("Filter by title"));
    filter_->setClearButtonEnabled(true);
    filter_->addAction(icon(Icon::Search), QLineEdit::LeadingPosition);
    auto* all = new QPushButton(tr("All"));
    auto* none = new QPushButton(tr("None"));
    all->setFlat(true);
    none->setFlat(true);
    auto* bar = new QHBoxLayout;
    bar->addWidget(filter_, 1);
    bar->addWidget(all);
    bar->addWidget(none);
    lay->addLayout(bar);

    list_ = new QListWidget;
    list_->setUniformItemSizes(true);
    int n = 1;
    for (const auto& e : entries) {
        const bool ok = e.value("available", true);
        QString title = QString::fromStdString(e.value("title", std::string{}));
        if (title.isEmpty()) title = tr("(untitled)");
        const QString len = clock(e.value("duration", 0.0));
        auto* it = new QListWidgetItem(QStringLiteral("%1.  %2").arg(n++, 2).arg(title) + (len.isEmpty() ? QString{} : QStringLiteral("   ·   ") + len));
        it->setData(Qt::UserRole, n - 2);
        it->setData(Qt::UserRole + 1, e.value("duration", 0.0));
        it->setFlags(ok ? (it->flags() | Qt::ItemIsUserCheckable) : (it->flags() & ~(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled)));
        it->setCheckState(ok ? Qt::Checked : Qt::Unchecked);
        if (!ok) it->setToolTip(tr("Private or deleted: can't be downloaded"));
        list_->addItem(it);
    }
    lay->addWidget(list_, 1);

    quality_ = new QComboBox;
    for (auto [text, id] : {std::pair{tr("Best available"), "best"}, {tr("1080p video"), "v1080-mp4"}, {tr("720p video"), "v720-mp4"},
                            {tr("480p video"), "v480-mp4"}, {tr("360p video"), "v360-mp4"}, {tr("Audio only (MP3)"), "a-mp3"},
                            {tr("Audio only (M4A)"), "a-m4a"}})
        quality_->addItem(text, QString::fromLatin1(id));
    summary_ = new QLabel;
    summary_->setProperty("subtle", true);
    auto* foot = new QHBoxLayout;
    foot->addWidget(summary_, 1);
    foot->addWidget(new QLabel(tr("Quality")));
    foot->addWidget(quality_);
    lay->addLayout(foot);

    auto* box = new QDialogButtonBox;
    go_ = box->addButton(tr("Download"), QDialogButtonBox::AcceptRole);
    go_->setIcon(icon(Icon::Download, true));
    box->addButton(QDialogButtonBox::Cancel);
    stylePrimary(box, go_);
    lay->addWidget(box);

    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(all, &QPushButton::clicked, this, [this] { checkAll(true); });
    connect(none, &QPushButton::clicked, this, [this] { checkAll(false); });
    connect(list_, &QListWidget::itemChanged, this, &PlaylistDialog::refresh);
    connect(filter_, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int i = 0; i < list_->count(); ++i) list_->item(i)->setHidden(!text.isEmpty() && !list_->item(i)->text().contains(text, Qt::CaseInsensitive));
    });
    refresh();
}

void PlaylistDialog::checkAll(bool on) {  // the visible ones only: the filter narrows what "all" means
    QSignalBlocker block(list_);
    for (int i = 0; i < list_->count(); ++i) {
        auto* it = list_->item(i);
        if (!it->isHidden() && (it->flags() & Qt::ItemIsUserCheckable)) it->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
    block.unblock();
    refresh();
}

void PlaylistDialog::refresh() {
    int n = 0;
    double seconds = 0;
    for (int i = 0; i < list_->count(); ++i)
        if (list_->item(i)->checkState() == Qt::Checked) {
            ++n;
            seconds += list_->item(i)->data(Qt::UserRole + 1).toDouble();
        }
    summary_->setText(n == 0 ? tr("Nothing selected") : tr("%n selected", "", n) + (seconds > 0 ? QStringLiteral(" · ") + clock(seconds) : QString{}));
    go_->setEnabled(n > 0);
}

std::vector<int> PlaylistDialog::selected() const {
    std::vector<int> out;
    for (int i = 0; i < list_->count(); ++i)
        if (list_->item(i)->checkState() == Qt::Checked) out.push_back(list_->item(i)->data(Qt::UserRole).toInt());
    return out;
}

std::string PlaylistDialog::option() const { return quality_->currentData().toString().toStdString(); }

}  // namespace fdl

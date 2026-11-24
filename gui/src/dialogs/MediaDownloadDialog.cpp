#include "fdl/gui/dialogs/MediaDownloadDialog.hpp"

#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include "fdl/gui/app/Format.hpp"
#include "fdl/service/media/Languages.hpp"
#include "fdl/gui/ui/FolderPicker.hpp"

namespace fdl {

bool MediaDownloadDialog::hasChoice(const MediaInfo& info) {
    return audioTracks(info).size() > 1 || !info.subtitles.empty();
}

MediaDownloadDialog::MediaDownloadDialog(const MediaInfo& info, Defaults defaults, QWidget* parent)
    : QDialog(parent), d_(std::move(defaults)) {
    setWindowTitle(tr("Download video"));
    setMinimumWidth(520);

    auto* heading = new QLabel(tr("Download video"));
    heading->setProperty("heading", true);
    auto* site = new QLabel(QString::fromStdString(info.extractor));
    site->setProperty("muted", true);

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft);
    form->setVerticalSpacing(10);

    name_ = new QLineEdit(QString::fromStdString(d_.title.empty() ? info.title : d_.title));
    connect(name_, &QLineEdit::textEdited, this, [this] { renamed_ = true; });
    form->addRow(tr("Name"), name_);

    quality_ = new QComboBox;
    for (const auto& o : mediaOptions(info)) {
        QString label = QString::fromStdString((o.kind == "audio" ? "♪ " : "") + o.label);
        if (o.size > 0) label += QStringLiteral("   ~") + humanSize(double(o.size));
        quality_->addItem(label, QString::fromStdString(o.id));
    }
    int pre = quality_->findData(QString::fromStdString(d_.preselected.format.empty() ? "best" : d_.preselected.format));
    quality_->setCurrentIndex(std::max(0, pre));
    form->addRow(tr("Quality"), quality_);

    auto tracks = audioTracks(info);
    if (tracks.size() > 1) {
        audio_ = new QComboBox;
        for (const auto& t : tracks) audio_->addItem(languageName(t.language, t.note), QString::fromStdString(t.language));
        int a = audio_->findData(QString::fromStdString(d_.preselected.audio.empty() ? preferredAudioLanguage(tracks) : d_.preselected.audio));
        audio_->setCurrentIndex(std::max(0, a));
        form->addRow(tr("Audio"), audio_);
    }
    if (!info.subtitles.empty()) {
        subs_ = new QListWidget;
        for (const auto& s : info.subtitles) {
            QString label = s.name.empty() ? languageName(s.language) : QString::fromStdString(s.name);
            auto* item = new QListWidgetItem(QStringLiteral("%1  (.%2)").arg(label, QString::fromStdString(s.ext)), subs_);
            item->setData(Qt::UserRole, QString::fromStdString(s.language));
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            bool ticked = std::any_of(d_.subs.begin(), d_.subs.end(), [&](const std::string& l) { return sameLanguageTrack(l, s.language); });
            item->setCheckState(ticked ? Qt::Checked : Qt::Unchecked);
        }
        subs_->setMaximumHeight(std::min(6, subs_->count()) * subs_->sizeHintForRow(0) + 2 * subs_->frameWidth() + 4);
        form->addRow(tr("Subtitles"), subs_);
        subFormat_ = new QComboBox;
        subFormat_->addItem(tr("As offered (.vtt where possible)"), QStringLiteral("vtt"));
        subFormat_->addItem(tr("SubRip (.srt)"), QStringLiteral("srt"));
        subFormat_->setCurrentIndex(d_.subFormat == "srt" ? 1 : 0);
        form->addRow(QString(), subFormat_);
    }

    folder_ = new FolderPicker(QString::fromStdString(d_.baseFolder));
    dir_ = folder_->edit();
    form->addRow(tr("Save to"), folder_);
    connect(dir_, &QLineEdit::textEdited, this, [this] { dirEdited_ = true; });
    connect(folder_, &FolderPicker::chosen, this, [this] { dirEdited_ = true; });
    if (!d_.preselected.dir.empty()) {
        dir_->setText(QString::fromStdString(d_.preselected.dir));
        dirEdited_ = true;
    } else {
        updateDir();
    }
    // Video and music-only live in different default folders.
    connect(quality_, &QComboBox::currentIndexChanged, this, [this] { if (!dirEdited_) updateDir(); });
    if (audio_) connect(audio_, &QComboBox::currentIndexChanged, this, [this] { if (!dirEdited_) updateDir(); });

    auto* hint = new QLabel(d_.smart ? tr("Smart downloads are on: once you've chosen the same way a few times for this site, "
                                          "fdl will start it by itself.")
                                     : QString());
    hint->setProperty("muted", true);
    hint->setWordWrap(true);
    hint->setVisible(d_.smart);

    auto* cancel = new QPushButton(tr("Cancel"));
    auto* ok = new QPushButton(tr("Download"));
    ok->setProperty("primary", true);
    ok->setDefault(true);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(ok, &QPushButton::clicked, this, &QDialog::accept);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    buttons->addWidget(cancel);
    buttons->addWidget(ok);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(22, 20, 22, 18);
    lay->setSpacing(10);
    lay->addWidget(heading);
    lay->addWidget(site);
    lay->addLayout(form);
    lay->addWidget(hint);
    lay->addLayout(buttons);
}

void MediaDownloadDialog::updateDir() {
    if (d_.defaultDir) dir_->setText(QString::fromStdString(d_.defaultDir(option(), audioLanguage())));
}

void MediaDownloadDialog::setRecentFolders(const QStringList& folders) { folder_->setRecentFolders(folders); }

std::string MediaDownloadDialog::option() const { return quality_->currentData().toString().toStdString(); }
std::string MediaDownloadDialog::title() const { return name_->text().trimmed().toStdString(); }
std::string MediaDownloadDialog::dir() const { return dir_->text().trimmed().toStdString(); }

bool MediaDownloadDialog::dirChanged() const {
    return d_.defaultDir && dir() != d_.defaultDir(option(), audioLanguage());
}

std::string MediaDownloadDialog::audioLanguage() const {
    return audio_ ? audio_->currentData().toString().toStdString() : std::string{};
}

std::string MediaDownloadDialog::subtitleFormat() const {
    return subFormat_ ? subFormat_->currentData().toString().toStdString() : std::string("vtt");
}

std::vector<std::string> MediaDownloadDialog::subtitleLanguages() const {
    std::vector<std::string> out;
    for (int i = 0; subs_ && i < subs_->count(); ++i)
        if (subs_->item(i)->checkState() == Qt::Checked) out.push_back(subs_->item(i)->data(Qt::UserRole).toString().toStdString());
    return out;
}

}  // namespace fdl

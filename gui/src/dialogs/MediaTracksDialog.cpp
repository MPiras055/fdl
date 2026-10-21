#include "fdl/gui/dialogs/MediaTracksDialog.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include "fdl/gui/media/Languages.hpp"

namespace fdl {

bool MediaTracksDialog::hasChoice(const MediaInfo& info) {
    return audioTracks(info).size() > 1 || !info.subtitles.empty();
}

MediaTracksDialog::MediaTracksDialog(const MediaInfo& info, const std::vector<std::string>& rememberedSubs,
                                     const std::string& subFormat, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Audio and subtitles"));
    auto* title = new QLabel(QStringLiteral("<b>%1</b>").arg(QString::fromStdString(info.title).toHtmlEscaped()));
    title->setWordWrap(true);
    auto* form = new QFormLayout;

    auto tracks = audioTracks(info);
    if (tracks.size() > 1) {
        audio_ = new QComboBox;
        for (const auto& t : tracks) audio_->addItem(languageName(t.language, t.note), QString::fromStdString(t.language));
        int pre = audio_->findData(QString::fromStdString(preferredAudioLanguage(tracks)));
        audio_->setCurrentIndex(std::max(0, pre));
        form->addRow(tr("Audio:"), audio_);
    }
    if (!info.subtitles.empty()) {
        subs_ = new QListWidget;
        for (const auto& s : info.subtitles) {
            QString label = s.name.empty() ? languageName(s.language) : QString::fromStdString(s.name);
            auto* item = new QListWidgetItem(QStringLiteral("%1  (.%2)").arg(label, QString::fromStdString(s.ext)), subs_);
            item->setData(Qt::UserRole, QString::fromStdString(s.language));
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            bool remembered = std::any_of(rememberedSubs.begin(), rememberedSubs.end(),
                                          [&](const std::string& l) { return sameLanguageTrack(l, s.language); });
            item->setCheckState(remembered ? Qt::Checked : Qt::Unchecked);
        }
        subs_->setMaximumHeight(std::min(8, subs_->count()) * subs_->sizeHintForRow(0) + 2 * subs_->frameWidth() + 4);
        form->addRow(tr("Subtitles:"), subs_);
        subFormat_ = new QComboBox;
        subFormat_->addItem(tr("As offered (WebVTT .vtt where possible)"), QStringLiteral("vtt"));
        subFormat_->addItem(tr("SubRip (.srt)"), QStringLiteral("srt"));
        subFormat_->setCurrentIndex(subFormat == "srt" ? 1 : 0);
        form->addRow(tr("Format:"), subFormat_);
        form->addRow(QString(), new QLabel(tr("<small>Saved as separate files next to the video.</small>")));
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Download"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* lay = new QVBoxLayout(this);
    lay->addWidget(title);
    lay->addLayout(form);
    lay->addWidget(buttons);
    resize(420, 0);
}

std::string MediaTracksDialog::audioLanguage() const {
    return audio_ ? audio_->currentData().toString().toStdString() : std::string{};
}

std::string MediaTracksDialog::subtitleFormat() const {
    return subFormat_ ? subFormat_->currentData().toString().toStdString() : std::string("vtt");
}

std::vector<std::string> MediaTracksDialog::subtitleLanguages() const {
    std::vector<std::string> out;
    for (int i = 0; subs_ && i < subs_->count(); ++i)
        if (subs_->item(i)->checkState() == Qt::Checked) out.push_back(subs_->item(i)->data(Qt::UserRole).toString().toStdString());
    return out;
}

}  // namespace fdl

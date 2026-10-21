#pragma once
#include <QDialog>

#include <string>
#include <vector>

#include "fdl/media/Media.hpp"

class QComboBox;
class QListWidget;

namespace fdl {

// Asked when a video offers a choice: which audio language, and which subtitles to save
// next to it (as separate files).
class MediaTracksDialog : public QDialog {
    Q_OBJECT
public:
    // `rememberedSubs` / `subFormat`: last time's choice, preselected.
    MediaTracksDialog(const MediaInfo& info, const std::vector<std::string>& rememberedSubs,
                      const std::string& subFormat, QWidget* parent = nullptr);
    // Worth asking: several audio languages or any subtitles.
    static bool hasChoice(const MediaInfo& info);

    std::string audioLanguage() const;  // "" = the default track
    std::vector<std::string> subtitleLanguages() const;
    std::string subtitleFormat() const;  // "vtt" | "srt"

private:
    QComboBox* audio_ = nullptr;
    QComboBox* subFormat_ = nullptr;
    QListWidget* subs_ = nullptr;
};

}  // namespace fdl

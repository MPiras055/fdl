#pragma once
#include <QDialog>
#include <QStringList>

#include <functional>
#include <string>
#include <vector>

#include "fdl/media/Media.hpp"
#include "fdl/model/Habits.hpp"

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;

namespace fdl {

class FolderPicker;

// The one place where a video download is configured: quality, audio, subtitles, name and
// folder. Shown when fdl doesn't already know what to do (smart downloads off, or no
// consistent earlier choice for this site). The browser extension never asks.
class MediaDownloadDialog : public QDialog {
    Q_OBJECT
public:
    struct Defaults {
        std::string title;                       // suggested file name (without extension)
        Choice preselected;                      // last time's choice for this site (format "" = best)
        std::vector<std::string> subs;           // subtitle languages to tick
        std::string subFormat = "vtt";
        bool smart = false;                      // says that the choice will be remembered and repeated
        std::string baseFolder;                  // the default download folder (root of the drop-down)
        std::function<std::string(const std::string& optionId, const std::string& audio)> defaultDir;
    };

    MediaDownloadDialog(const MediaInfo& info, Defaults defaults, QWidget* parent = nullptr);

    // Worth asking about the tracks: several audio languages or any subtitles.
    static bool hasChoice(const MediaInfo& info);

    std::string option() const;
    std::string audioLanguage() const;  // "" = the default track
    std::vector<std::string> subtitleLanguages() const;
    std::string subtitleFormat() const;  // "vtt" | "srt"
    std::string title() const;
    std::string dir() const;
    bool renamed() const { return renamed_; }
    bool dirChanged() const;  // a folder other than the default one
    void setRecentFolders(const QStringList& folders);

private:
    void updateDir();

    Defaults d_;
    FolderPicker* folder_;
    QLineEdit *name_, *dir_;
    QComboBox *quality_, *audio_ = nullptr, *subFormat_ = nullptr;
    QListWidget* subs_ = nullptr;
    bool renamed_ = false, dirEdited_ = false;
};

}  // namespace fdl

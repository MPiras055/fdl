#pragma once
#include <QDialog>

#include <nlohmann/json_fwd.hpp>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace fdl {

// A playlist's videos with check boxes and one quality for the whole batch. Each checked
// video becomes a download of its own, so one that fails doesn't stop the others.
class PlaylistDialog : public QDialog {
    Q_OBJECT
public:
    PlaylistDialog(const nlohmann::json& question, QWidget* parent = nullptr);

    std::vector<int> selected() const;  // indexes into the question's "entries"
    std::string option() const;         // a media option id: "best", "v720-mp4", "a-mp3"...

private:
    void refresh();  // count, total time, button state
    void checkAll(bool on);

    QListWidget* list_;
    QLineEdit* filter_;
    QComboBox* quality_;
    QLabel* summary_;
    QPushButton* go_;
};

}  // namespace fdl

#pragma once
#include <QDialog>
#include <QStringList>

#include "fdl/model/Download.hpp"
#include "fdl/net/Probe.hpp"
#include "fdl/model/Settings.hpp"

class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QToolButton;
class QWidget;

namespace fdl {

class ElidedLabel;
class FileBadge;
class FolderPicker;

// "Download file": the address, what the server says about it (a card with the file's kind,
// its size and whether it resumes), where to save it. Everything has its place from the start:
// the server's answer fills in text, it never changes the dialog's size.
class AddDownloadDialog : public QDialog {
    Q_OBJECT
public:
    AddDownloadDialog(const Settings& settings, const DownloadRequest& prefill, QWidget* parent = nullptr);
    DownloadRequest request() const;
    bool startNow() const { return startNow_; }  // "Download" vs "Download later"
    // What the user did, for fdl's memory of their habits (see model/Habits.hpp).
    bool renamed() const { return renamed_; }   // typed their own file name
    bool dirChanged() const;                    // a folder other than the category's default
    // Folder to preselect (a habit the dialog isn't sure enough about to apply silently).
    void setPreferredDir(const std::string& dir);
    void setRecentFolders(const QStringList& folders);

private:
    void probeUrl();
    void onProbed(const QString& url, const ProbeResult& r);
    void updateDirFromCategory();
    void tryAccept(bool startNow);
    void showProblem(const QString& text);

    const Settings& settings_;
    DownloadRequest base_;
    FolderPicker* folder_;
    QLineEdit *url_, *name_, *dir_, *referrer_, *cookies_, *user_, *pass_, *checksum_;
    QComboBox* category_;
    QSpinBox* conns_;
    FileBadge* badge_;
    QLabel *size_, *resume_, *host_;
    ElidedLabel* problem_;
    QWidget* advanced_;
    QToolButton* advancedToggle_;
    QString probedUrl_;
    bool startNow_ = true;
    bool renamed_ = false;
    bool dirPinned_ = false;  // a remembered folder: the probe's category guess must not replace it
};

}  // namespace fdl

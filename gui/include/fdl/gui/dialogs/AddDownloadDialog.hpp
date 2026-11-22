#pragma once
#include <QDialog>
#include <QStringList>

#include "fdl/model/Download.hpp"
#include "fdl/net/Probe.hpp"
#include "fdl/model/Settings.hpp"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;

namespace fdl {
class FolderPicker;
}

namespace fdl {

class AddDownloadDialog : public QDialog {
    Q_OBJECT
public:
    AddDownloadDialog(const Settings& settings, const DownloadRequest& prefill, QWidget* parent = nullptr);
    DownloadRequest request() const;
    bool startNow() const;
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

    const Settings& settings_;
    DownloadRequest base_;
    FolderPicker* folder_;
    QLineEdit *url_, *name_, *dir_, *referrer_, *cookies_, *user_, *pass_, *checksum_;
    QComboBox* category_;
    QSpinBox* conns_;
    QCheckBox* startNow_;
    QLabel* info_;
    QString probedUrl_;
    bool renamed_ = false;
    bool dirPinned_ = false;  // a remembered folder: the probe's category guess must not replace it
};

}  // namespace fdl

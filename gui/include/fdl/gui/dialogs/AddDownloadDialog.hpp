#pragma once
#include <QDialog>

#include "fdl/model/Download.hpp"
#include "fdl/net/Probe.hpp"
#include "fdl/model/Settings.hpp"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;

namespace fdl {

class AddDownloadDialog : public QDialog {
    Q_OBJECT
public:
    AddDownloadDialog(const Settings& settings, const DownloadRequest& prefill, QWidget* parent = nullptr);
    DownloadRequest request() const;
    bool startNow() const;

private:
    void probeUrl();
    void onProbed(const QString& url, const ProbeResult& r);
    void updateDirFromCategory();

    const Settings& settings_;
    DownloadRequest base_;
    QLineEdit *url_, *name_, *dir_, *referrer_, *cookies_, *user_, *pass_, *checksum_;
    QComboBox* category_;
    QSpinBox* conns_;
    QCheckBox* startNow_;
    QLabel* info_;
    QString probedUrl_;
};

}  // namespace fdl

#pragma once
#include <QDialog>

#include "fdl/model/Settings.hpp"

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;
class QTabWidget;
class QTableWidget;
class QTimeEdit;

namespace fdl {

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    enum Page { General, Connection, Scheduler, Categories };
    SettingsDialog(const Settings& s, QWidget* parent = nullptr);
    Settings settings() const;
    void showPage(Page p);
    bool forgetHabits() const { return forgetHabits_; }  // wipe what smart downloads learned

private:
    Settings base_;
    QTabWidget* tabs_;
    QLineEdit *dir_, *proxy_, *ua_, *clipExt_;
    QSpinBox *conns_, *concurrent_, *limit_, *idle_;
    QCheckBox *useCats_, *clipboard_, *updates_, *schedOn_, *adaptive_, *extract_, *deleteArchive_;
    QSpinBox* extractThreads_;
    QTimeEdit *start_, *stop_;
    QCheckBox* smart_;
    QComboBox* theme_;
    QComboBox* accent_;
    bool forgetHabits_ = false;
    QTableWidget* cats_;
};

}  // namespace fdl

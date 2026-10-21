#pragma once
#include <QDialog>

#include <vector>

#include "fdl/util/Leftovers.hpp"

class QLabel;
class QTreeWidget;

namespace fdl {

// Lists leftovers of interrupted downloads (see findLeftovers) and moves the checked ones
// to the trash.
class CleanupDialog : public QDialog {
    Q_OBJECT
public:
    CleanupDialog(std::vector<Leftover> items, QWidget* parent = nullptr);

private:
    void updateTotal();
    void moveToTrash();

    std::vector<Leftover> items_;
    QTreeWidget* list_;
    QLabel* total_;
};

}  // namespace fdl

#pragma once
// What every dialog shares, so none looks bare: a header (icon tile, title, one line saying
// what the dialog is for), primary/secondary buttons, and one spacing.
#include <QString>

#include "fdl/gui/ui/Icons.hpp"

class QDialog;
class QDialogButtonBox;
class QPushButton;
class QVBoxLayout;
class QWidget;

namespace fdl {

// Standard outer layout of a dialog: 20 px margins, 14 px between blocks.
QVBoxLayout* dialogLayout(QDialog* dlg);

// An icon tile with a title and a subtitle; goes at the top of the dialog's layout.
QWidget* dialogHeader(Icon icon, const QString& title, const QString& subtitle = {});

// Marks `button` as the dialog's main action (accent colour, Enter triggers it) and gives
// the others their usual look. Call once the box is filled.
void stylePrimary(QDialogButtonBox* box, QPushButton* primary);

}  // namespace fdl

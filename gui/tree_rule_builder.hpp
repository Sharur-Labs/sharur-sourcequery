#pragma once

#include <QString>

class QWidget;

namespace sq::gui {

// Returns the rule to put in the editor, or an empty string if the dialog is canceled.
[[nodiscard]] QString buildTreeRule(QWidget *parent);

} // namespace sq::gui

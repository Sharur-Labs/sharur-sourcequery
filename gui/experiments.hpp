#pragma once

class QWidget;

namespace sq::gui {

// Optional workspace for the independently installed native experiment gallery.
QWidget *makeExperiments(QWidget *parent = nullptr);

} // namespace sq::gui

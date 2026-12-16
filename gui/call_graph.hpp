#pragma once

#include "backend.hpp"

#include <QWidget>

#include <functional>

namespace sq::gui {

class CallGraph final : public QWidget {
public:
  explicit CallGraph(QWidget *parent = nullptr);
  ~CallGraph() override;

  void setSnapshot(std::shared_ptr<const QuerySnapshot> snapshot);
  void selectFunction(const Location &location);
  std::function<void(const Location &)> onSelected;

private:
  class View;
  std::unique_ptr<View> view_;
};

} // namespace sq::gui

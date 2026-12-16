#pragma once

#include "backend.hpp"

#include <QWidget>

#include <functional>

class QLabel;
class QTreeView;

namespace sq::gui {

class RepositoryModel;

class RepositoryExplorer final : public QWidget {
public:
  explicit RepositoryExplorer(QWidget *parent = nullptr);

  void setWorkspace(const Workspace &workspace);
  // File rows use line and column zero. Directories have no source location.
  [[nodiscard]] Location selectedLocation() const;
  bool selectLocation(const Location &location, bool notify = false);

  std::function<void(const Location &)> onSelected;

private:
  RepositoryModel *model_ = nullptr;
  QTreeView *tree_ = nullptr;
  QLabel *rootLabel_ = nullptr;
  QLabel *summary_ = nullptr;
  QLabel *coverage_ = nullptr;
  QLabel *empty_ = nullptr;
  bool notifySelection_ = true;
};

} // namespace sq::gui

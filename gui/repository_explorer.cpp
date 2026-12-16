#include "repository_explorer.hpp"

#include <QAbstractItemModel>
#include <QFileInfo>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLocale>
#include <QScopedValueRollback>
#include <QStringList>
#include <QStyle>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <utility>

namespace sq::gui {
namespace {

QString countText(std::size_t count, const QString &singular, const QString &plural) {
  return (count == 1 ? singular : plural).arg(QLocale().toString(static_cast<qulonglong>(count)));
}

QString fileCount(std::size_t count) {
  return countText(count, QStringLiteral("%1 file"), QStringLiteral("%1 files"));
}

QString functionCount(std::size_t count) {
  return countText(count, QStringLiteral("%1 function"), QStringLiteral("%1 functions"));
}

QString tooltip(const QString &text) {
  return QStringLiteral("<qt>%1</qt>").arg(text.toHtmlEscaped());
}

struct Declaration {
  QString name;
  int line;
  int column;
};

struct Entry {
  bool file = false;
  QString name;
  QString path;
  QString language;
  Entry *parent = nullptr;
  int row = 0;
  std::size_t files = 0;
  std::size_t functions = 0;
  std::vector<std::unique_ptr<Entry>> children;
  std::vector<Declaration> declarations;
};

Entry &addEntry(Entry &parent, const QString &name, const QString &path) {
  auto entry = std::make_unique<Entry>();
  entry->name = name;
  entry->path = path;
  entry->parent = &parent;
  parent.children.push_back(std::move(entry));
  return *parent.children.back();
}

void sortEntries(Entry &entry) {
  std::sort(entry.children.begin(), entry.children.end(), [](const auto &left, const auto &right) {
    if (left->file != right->file) {
      return !left->file;
    }
    const auto order = QString::compare(left->name, right->name, Qt::CaseInsensitive);
    return order == 0 ? left->name < right->name : order < 0;
  });
  for (std::size_t i = 0; i < entry.children.size(); ++i) {
    auto &child = *entry.children[i];
    child.row = static_cast<int>(i);
    sortEntries(child);
  }
}

QLabel *makeLabel(const QString &name, QWidget *parent) {
  auto *label = new QLabel(parent);
  label->setObjectName(name);
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(true);
  return label;
}

} // namespace

class RepositoryModel final : public QAbstractItemModel {
public:
  explicit RepositoryModel(QWidget *parent)
      : QAbstractItemModel(parent), root_(std::make_unique<Entry>()),
        folderIcon_(parent->style()->standardIcon(QStyle::SP_DirIcon)),
        fileIcon_(parent->style()->standardIcon(QStyle::SP_FileIcon)) {}

  void setFiles(const std::vector<File> &files) {
    auto root = std::make_unique<Entry>();
    QHash<QString, Entry *> byPath;
    QHash<QString, Entry *> directories;
    for (const auto &file : files) {
      const auto parts = file.path.split(u'/');
      auto *directory = root.get();
      QString path;
      for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        if (i > 0) {
          path += u'/';
        }
        path += parts[i];
        auto &child = directories[path];
        if (!child) {
          child = &addEntry(*directory, parts[i], path);
        }
        directory = child;
      }
      auto &entry = addEntry(*directory, parts.back(), file.path);
      entry.file = true;
      entry.language = file.language;
      entry.files = 1;
      entry.functions = file.functions.size();
      entry.declarations.reserve(entry.functions);
      for (const auto &function : file.functions) {
        entry.declarations.push_back({function.name, function.location.line, function.location.column});
      }
      byPath.insert(file.path, &entry);
      for (auto *ancestor = directory; ancestor; ancestor = ancestor->parent) {
        ++ancestor->files;
        ancestor->functions += entry.functions;
      }
    }
    sortEntries(*root);

    beginResetModel();
    root_ = std::move(root);
    byPath_ = std::move(byPath);
    endResetModel();
  }

  std::size_t files() const { return root_->files; }
  std::size_t functions() const { return root_->functions; }

  int columnCount(const QModelIndex & = {}) const override { return 2; }

  int rowCount(const QModelIndex &parent = {}) const override {
    if (parent.column() > 0) {
      return 0;
    }
    const auto *entry = directoryOrFile(parent);
    if (!entry) {
      return 0;
    }
    return static_cast<int>(entry->file ? entry->declarations.size() : entry->children.size());
  }

  QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override {
    if (!hasIndex(row, column, parent)) {
      return {};
    }
    // The index points at its parent. Function rows use the owning file's compact declarations.
    return createIndex(row, column, directoryOrFile(parent));
  }

  QModelIndex parent(const QModelIndex &index) const override {
    if (!index.isValid()) {
      return {};
    }
    const auto *entry = static_cast<const Entry *>(index.internalPointer());
    return entryIndex(*entry);
  }

  QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
    if (orientation != Qt::Horizontal || section < 0 || section >= columnCount()) {
      return {};
    }
    if (role == Qt::DisplayRole) {
      return section == 0 ? tr("Path or function") : tr("Details");
    }
    if (role == Qt::TextAlignmentRole) {
      return static_cast<int>((section == 0 ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
    }
    return {};
  }

  QVariant data(const QModelIndex &index, int role) const override {
    if (!index.isValid()) {
      return {};
    }
    if (role == Qt::TextAlignmentRole && index.column() == 1) {
      return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
    }
    const auto *container = static_cast<const Entry *>(index.internalPointer());
    if (container->file) {
      const auto &declaration = container->declarations[index.row()];
      if (role == Qt::DisplayRole) {
        return index.column() == 0 ? declaration.name : coordinates(declaration);
      }
      if (role == Qt::ToolTipRole) {
        return tooltip(tr("%1 — %2:%3").arg(declaration.name, container->path, coordinates(declaration)));
      }
      return {};
    }
    const auto &entry = *container->children[index.row()];
    if (role == Qt::DecorationRole && index.column() == 0) {
      return entry.file ? fileIcon_ : folderIcon_;
    }
    if (role == Qt::DisplayRole) {
      if (index.column() == 0) {
        return entry.name;
      }
      return entry.file ? functionCount(entry.functions)
                        : tr("%1 · %2").arg(fileCount(entry.files), functionCount(entry.functions));
    }
    if (role == Qt::ToolTipRole) {
      if (entry.file) {
        return tooltip(tr("%1 · %2 · %3").arg(entry.path, entry.language, functionCount(entry.functions)));
      }
      return tooltip(tr("%1 · %2 · %3").arg(entry.path, fileCount(entry.files), functionCount(entry.functions)));
    }
    return {};
  }

  Location location(const QModelIndex &index) const {
    if (!index.isValid()) {
      return {};
    }
    const auto *container = static_cast<const Entry *>(index.internalPointer());
    if (container->file) {
      const auto &declaration = container->declarations[index.row()];
      return {container->path, declaration.line, declaration.column};
    }
    const auto &entry = *container->children[index.row()];
    return entry.file ? Location{entry.path, 0, 0} : Location{};
  }

  QModelIndex findLocation(const Location &location) const {
    const auto *entry = byPath_.value(location.path);
    if (!entry) {
      return {};
    }
    if (location.line == 0 && location.column == 0) {
      return entryIndex(*entry);
    }
    const auto found = std::find_if(entry->declarations.begin(), entry->declarations.end(),
                                    [&location](const Declaration &declaration) {
      return declaration.line == location.line && declaration.column == location.column;
    });
    if (found == entry->declarations.end()) {
      return {};
    }
    return createIndex(static_cast<int>(found - entry->declarations.begin()), 0, entry);
  }

private:
  static QString coordinates(const Declaration &declaration) {
    return QStringLiteral("%1:%2").arg(declaration.line).arg(declaration.column);
  }

  Entry *directoryOrFile(const QModelIndex &index) const {
    if (!index.isValid()) {
      return root_.get();
    }
    auto *container = static_cast<Entry *>(index.internalPointer());
    return container->file ? nullptr : container->children[index.row()].get();
  }

  QModelIndex entryIndex(const Entry &entry) const {
    return entry.parent ? createIndex(entry.row, 0, entry.parent) : QModelIndex{};
  }

  std::unique_ptr<Entry> root_;
  QHash<QString, Entry *> byPath_;
  QIcon folderIcon_;
  QIcon fileIcon_;
};

RepositoryExplorer::RepositoryExplorer(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("repositoryExplorer"));
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(6);

  rootLabel_ = makeLabel(QStringLiteral("repositoryRoot"), this);
  rootLabel_->setWordWrap(false);
  rootLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  auto titleFont = rootLabel_->font();
  titleFont.setWeight(QFont::DemiBold);
  titleFont.setPixelSize(16);
  rootLabel_->setFont(titleFont);
  layout->addWidget(rootLabel_);

  summary_ = makeLabel(QStringLiteral("repositorySummary"), this);
  coverage_ = makeLabel(QStringLiteral("repositoryCoverage"), this);
  layout->addWidget(summary_);
  layout->addWidget(coverage_);

  tree_ = new QTreeView(this);
  tree_->setObjectName(QStringLiteral("repositoryTree"));
  tree_->setAccessibleName(tr("Indexed repository files and functions"));
  tree_->setSelectionMode(QAbstractItemView::SingleSelection);
  tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
  tree_->setUniformRowHeights(true);
  tree_->setAlternatingRowColors(true);
  tree_->setIndentation(15);
  tree_->setIconSize(QSize(15, 15));
  tree_->setTextElideMode(Qt::ElideRight);
  tree_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
  model_ = new RepositoryModel(tree_);
  tree_->setModel(model_);
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
  tree_->header()->resizeSection(1, 134);
  layout->addWidget(tree_, 1);

  empty_ = makeLabel(QStringLiteral("repositoryEmpty"), this);
  empty_->setAlignment(Qt::AlignCenter);
  layout->addWidget(empty_, 1);

  connect(tree_->selectionModel(), &QItemSelectionModel::currentChanged, this,
          [this](const QModelIndex &current) {
    if (notifySelection_ && onSelected) {
      const auto location = model_->location(current);
      if (!location.path.isEmpty()) {
        onSelected(location);
      }
    }
  });
  setWorkspace({});
}

void RepositoryExplorer::setWorkspace(const Workspace &workspace) {
  model_->setFiles(workspace.files);
  const bool opened = !workspace.root.isEmpty();
  const auto name = QFileInfo(workspace.root).fileName();
  rootLabel_->setText(opened ? (name.isEmpty() ? workspace.root : name) : tr("Repository"));
  rootLabel_->setToolTip(opened ? tooltip(workspace.root) : QString{});
  summary_->setText(tr("%1 · %2").arg(fileCount(model_->files()), functionCount(model_->functions())));
  summary_->setVisible(opened);

  const auto &coverage = workspace.coverage;
  QStringList coverageNotes;
  if (coverage.parse_error_files > 0) {
    coverageNotes.push_back(countText(coverage.parse_error_files, tr("%1 file with parse errors"),
                                      tr("%1 files with parse errors")));
  }
  if (coverage.discovery_warnings > 0) {
    coverageNotes.push_back(countText(coverage.discovery_warnings, tr("%1 discovery warning"),
                                      tr("%1 discovery warnings")));
  }
  coverage_->setText(coverageNotes.isEmpty()
                         ? (model_->files() == 0 ? tr("Empty index") : tr("No index warnings"))
                         : coverageNotes.join(QStringLiteral(" · ")));
  coverage_->setToolTip(workspace.warnings.isEmpty() ? QString{} : tooltip(workspace.warnings));
  coverage_->setVisible(opened);

  const bool hasFiles = model_->files() > 0;
  tree_->setVisible(hasFiles);
  empty_->setVisible(!hasFiles);
  empty_->setText(opened ? tr("No source files were indexed.") : tr("Open a folder to browse its source."));
}

Location RepositoryExplorer::selectedLocation() const {
  return model_->location(tree_->currentIndex());
}

bool RepositoryExplorer::selectLocation(const Location &location, bool notify) {
  const auto index = model_->findLocation(location);
  if (!index.isValid()) {
    return false;
  }
  std::vector<QModelIndex> ancestors;
  for (auto parent = index.parent(); parent.isValid(); parent = parent.parent()) {
    ancestors.push_back(parent);
  }
  for (auto parent = ancestors.rbegin(); parent != ancestors.rend(); ++parent) {
    tree_->expand(*parent);
  }
  {
    const QScopedValueRollback suppress(notifySelection_, false);
    tree_->setCurrentIndex(index);
    tree_->scrollTo(index);
  }
  if (notify && onSelected) {
    const auto selected = model_->location(index);
    onSelected(selected);
  }
  return true;
}

} // namespace sq::gui

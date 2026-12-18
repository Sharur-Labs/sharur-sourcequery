#include "code_map.hpp"
#include "map_canvas.hpp"

#include <algorithm>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QShortcut>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

namespace sq::gui {
namespace {
QLabel *label(const QString &text, const char *name) {
  auto *item = new QLabel(text);
  item->setTextFormat(Qt::PlainText);
  item->setObjectName(name);
  return item;
}

QPushButton *button(const QString &text, const char *name) {
  auto *item = new QPushButton(text);
  item->setObjectName(name);
  item->setCursor(Qt::PointingHandCursor);
  return item;
}
} // namespace

CodeMap::CodeMap(QWidget *parent) : QWidget(parent) {
  setObjectName("codeMap");
  workers_.setMaxThreadCount(1);
  auto *page = new QHBoxLayout(this);
  page->setContentsMargins(0, 0, 0, 0);
  page->setSpacing(0);
  auto *main = new QVBoxLayout;
  main->setContentsMargins(0, 0, 0, 0);
  main->setSpacing(0);
  page->addLayout(main, 1);
  auto *tools = new QHBoxLayout;
  tools->setContentsMargins(12, 10, 12, 10);
  tools->setSpacing(6);
  main->addLayout(tools);
  back_ = button(tr("← Back"), "mapBack");
  overview_ = button(tr("Overview"), "mapOverview");
  tools->addWidget(back_);
  tools->addWidget(overview_);
  caption_ = label(tr("Code map"), "mapCaption");
  caption_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  tools->addSpacing(8);
  tools->addWidget(caption_, 1);
  auto *out = button(QStringLiteral("−"), "mapZoomOut");
  auto *in = button(QStringLiteral("+"), "mapZoomIn");
  out->setAccessibleName(tr("Zoom out"));
  in->setAccessibleName(tr("Zoom in"));
  auto *fit = button(tr("Fit"), "mapFit");
  zoom_ = label("100%", "mapZoom");
  zoom_->setAlignment(Qt::AlignCenter);
  zoom_->setMinimumWidth(48);
  tools->addWidget(out);
  tools->addWidget(zoom_);
  tools->addWidget(in);
  tools->addWidget(fit);
  canvas_ = new MapCanvas(this);
  canvas_->setObjectName("mapCanvas");
  main->addWidget(canvas_, 1);
  status_ = label(tr("Open a folder to explore its calls."), "mapStatus");
  status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  main->addWidget(status_);

  auto *rail = new QFrame;
  rail->setObjectName("mapRail");
  rail->setFixedWidth(266);
  page->addWidget(rail);
  auto *side = new QVBoxLayout(rail);
  side->setContentsMargins(16, 16, 16, 16);
  side->setSpacing(9);
  side->addWidget(label(tr("REPOSITORY"), "mapSection"));
  summary_ = label({}, "mapSummary");
  summary_->setWordWrap(true);
  side->addWidget(summary_);
  find_ = new QLineEdit;
  find_->setObjectName("mapSearch");
  find_->setPlaceholderText(tr("Find a file or function…"));
  find_->setAccessibleName(tr("Find a file or function"));
  find_->setClearButtonEnabled(true);
  side->addWidget(find_);
  matches_ = new QListWidget;
  matches_->setObjectName("mapMatches");
  matches_->setAccessibleName(tr("Matching definitions"));
  matches_->setMaximumHeight(138);
  matches_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  matches_->setTextElideMode(Qt::ElideMiddle);
  matches_->hide();
  side->addWidget(matches_);
  side->addSpacing(8);
  side->addWidget(label(tr("SELECTION"), "mapSection"));
  title_ = label({}, "mapSelection");
  detail_ = label({}, "mapDetail");
  for (auto *line : {title_, detail_}) {
    line->setWordWrap(true);
    line->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    line->setMaximumHeight(72);
    side->addWidget(line);
  }
  auto *actions = new QHBoxLayout;
  expand_ = button({}, "mapExpand");
  actions->addWidget(expand_, 1);
  hops_ = new QComboBox;
  hops_->setObjectName("mapHops");
  hops_->setAccessibleName(tr("Call distance"));
  for (int i = 1; i <= 6; ++i) hops_->addItem(i == 1 ? tr("1 hop") : tr("%1 hops").arg(i), i);
  hops_->setCurrentIndex(1);
  actions->addWidget(hops_);
  side->addLayout(actions);
  source_ = button(tr("Open in Repository"), "mapSource");
  copy_ = button(tr("Copy graph query"), "mapCopy");
  side->addWidget(source_);
  side->addWidget(copy_);
  side->addSpacing(8);
  linksHeading_ = label({}, "mapSection");
  links_ = new QListWidget;
  links_->setObjectName("mapLinks");
  links_->setAccessibleName(tr("Connected nodes"));
  links_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  links_->setTextElideMode(Qt::ElideMiddle);
  links_->setMinimumHeight(0);
  links_->setCursor(Qt::PointingHandCursor);
  links_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  side->addWidget(linksHeading_);
  side->addWidget(links_, 1);
  auto followLink = [this](QListWidgetItem *item) {
    const auto key = item->data(Qt::UserRole).toString();
    canvas_->selectNode(key);
    canvas_->setFocus();
    select(key);
  };
  connect(links_, &QListWidget::itemClicked, this, followLink);
  connect(links_, &QListWidget::itemActivated, this, followLink);
  auto *legend = new QHBoxLayout;
  for (auto *key : {label(tr("● Folder"), "mapDir"), label(tr("● File"), "mapFile"),
                    label(tr("● Function"), "mapFunction")}) legend->addWidget(key);
  side->addLayout(legend);
  auto *hint = label(tr("Drag to pan · Scroll to zoom\nDouble-click to expand or focus"), "mapHint");
  hint->setWordWrap(true);
  side->addWidget(hint);
  setStyleSheet(QStringLiteral(R"(
    QFrame#mapRail { background: #181d24; border-left: 1px solid #303843; }
    QLabel#mapSection { font-size: 11px; font-weight: 600; letter-spacing: 1px; color: #9faebd; }
    QLabel#mapSelection { font-size: 17px; font-weight: 600; }
    QLabel#mapCaption { font-weight: 600; }
    QLabel#mapDetail, QLabel#mapHint, QLabel#mapZoom, QLabel#mapStatus { color: #a9b6c4; }
    QLabel#mapHint { font-size: 12px; }
    QLabel#mapStatus { padding: 7px 14px; }
    QLineEdit#mapSearch, QListWidget#mapMatches { background: #11161c; border: 1px solid #36414e; border-radius: 4px; padding: 6px; }
    QLineEdit#mapSearch:focus { border-color: #75d3c1; }
    QListWidget#mapMatches::item { padding: 4px; }
    QListWidget#mapLinks { border: none; background: transparent; }
    QListWidget#mapLinks::item { border-top: 1px solid #303843; padding: 6px 2px; }
    QListWidget#mapLinks::item:hover { background: #252e39; }
    QPushButton#mapExpand { background: #e7b366; color: #10151a; font-weight: 600; }
    QPushButton#mapExpand:hover { background: #f4c98c; }
    QLabel#mapDir { color: #e7b366; } QLabel#mapFile { color: #75d3c1; }
    QLabel#mapFunction { color: #a8bffd; }
  )"));
  canvas_->onSelect = [this](const QString &key) { select(key); };
  canvas_->onActivate = [this](const QString &key) { activate(key); };
  canvas_->onZoom = [this](int percent) { zoom_->setText(tr("%1%").arg(percent)); };
  connect(in, &QPushButton::clicked, this, [this] { canvas_->zoomBy(1.25); });
  connect(out, &QPushButton::clicked, this, [this] { canvas_->zoomBy(0.8); });
  connect(fit, &QPushButton::clicked, canvas_, &MapCanvas::fit);
  connect(back_, &QPushButton::clicked, this, [this] {
    if (history_.isEmpty()) return;
    auto state = history_.takeLast();
    options_ = std::move(state.options);
    selected_ = std::move(state.selected);
    rebuild();
  });
  connect(overview_, &QPushButton::clicked, this, [this] {
    history_.clear();
    find_->clear();
    selected_.clear();
    options_ = {};
    rebuild();
  });
  connect(expand_, &QPushButton::clicked, this, [this] { activate(selected_); });
  connect(source_, &QPushButton::clicked, this, [this] {
    const auto loc = location();
    if (onOpen && !loc.path.isEmpty()) onOpen(loc);
  });
  connect(hops_, &QComboBox::activated, this, [this] {
    if (!options_.focus.isEmpty() && options_.focus == selected_) {
      options_.hops = hops_->currentData().toInt();
      rebuild();
    }
  });
  connect(copy_, &QPushButton::clicked, this, [this] {
    if (!selected_.startsWith("n:")) return;
    const auto query = QStringLiteral("GRAPH CALLS AROUND %1 HOPS %2 JSON;")
                           .arg(selected_.mid(2)).arg(hops_->currentData().toInt());
    QApplication::clipboard()->setText(query);
    status_->setText(tr("Copied the GRAPH query for this function and hop distance."));
  });
  auto *debounce = new QTimer(this);
  debounce->setSingleShot(true);
  connect(find_, &QLineEdit::textChanged, this, [this, debounce] {
    matches_->clear();
    matches_->hide();
    debounce->start(160);
  });
  connect(debounce, &QTimer::timeout, this, &CodeMap::search);
  connect(find_, &QLineEdit::returnPressed, this, [this, debounce] {
    debounce->stop();
    search();
    openMatch();
  });
  connect(matches_, &QListWidget::itemClicked, this, [this] { openMatch(); });
  connect(matches_, &QListWidget::itemActivated, this, [this] { openMatch(); });
  auto *shortcut = new QShortcut(QKeySequence::Find, this);
  shortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(shortcut, &QShortcut::activated, this, [this] { find_->setFocus(); find_->selectAll(); });
  setSnapshot({});
}

CodeMap::~CodeMap() {
  workers_.clear();
  workers_.waitForDone();
}

void CodeMap::setSnapshot(std::shared_ptr<const QuerySnapshot> snapshot) {
  ++revision_;
  workers_.clear();
  snapshot_ = std::move(snapshot);
  graph_.reset();
  options_ = {};
  history_.clear();
  find_->clear();
  find_->setEnabled(false);
  back_->setEnabled(false);
  overview_->setEnabled(false);
  canvas_->setScene({});
  summary_->clear();
  caption_->setText(tr("Code map"));
  status_->setToolTip({});
  select({});
  status_->setText(snapshot_ ? tr("Preparing the code map…") : tr("Open a folder to explore its calls."));
  if (snapshot_ && isVisible()) rebuild();
}

void CodeMap::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (snapshot_ && !graph_) rebuild();
}

void CodeMap::rebuild() {
  if (!snapshot_) return;
  const auto revision = ++revision_;
  workers_.clear();
  status_->setText(tr("Laying out calls…"));
  workers_.start([this, revision, snapshot = snapshot_, options = options_, graph = graph_]() mutable {
    MapScene scene;
    QString error;
    try {
      if (!graph) graph = snapshot->codeGraph();
      scene = projectMap(*graph, options);
    } catch (const std::exception &e) {
      error = QString::fromUtf8(e.what());
    }
    QMetaObject::invokeMethod(this, [this, revision, graph = std::move(graph),
                                   scene = std::move(scene), error]() mutable {
      if (revision != revision_) return;
      if (!error.isEmpty()) {
        status_->setText(error);
        status_->setToolTip(error);
        return;
      }
      graph_ = std::move(graph);
      canvas_->setScene(std::move(scene));
      canvas_->fit();
      const auto &view = canvas_->scene();
      summary_->setText(tr("%1 files · %2 functions\n%3 call sites")
                        .arg(graph_->files.size()).arg(graph_->functions.size()).arg(graph_->calls.size()));
      caption_->setText(options_.focus.isEmpty() ? tr("Repository map") :
                        tr("%1-hop neighborhood").arg(options_.hops));
      auto status = tr("%1 nodes   ·   %2 links   ·   %3 calls without a target")
                       .arg(view.nodes.size()).arg(view.edges.size()).arg(view.unresolved);
      if (view.hidden) status += tr("   ·   %1 hidden · Search or focus to narrow").arg(view.hidden);
      status_->setText(status);
      status_->setToolTip(status);
      overview_->setEnabled(true);
      back_->setEnabled(!history_.isEmpty());
      find_->setEnabled(true);
      hops_->setCurrentIndex(options_.hops - 1);
      canvas_->selectNode(selected_);
      select(selected_);
    }, Qt::QueuedConnection);
  });
}

Location CodeMap::location() const {
  if (!graph_) return {};
  const auto id = selected_.mid(2).toUInt();
  if (selected_.startsWith("n:") && id && id <= graph_->functions.size()) {
    const auto &fn = graph_->functions[id - 1];
    return {QString::fromStdString(graph_->files[fn.file - 1].path), fn.line, fn.column};
  }
  if (selected_.startsWith("f:") && id && id <= graph_->files.size())
    return {QString::fromStdString(graph_->files[id - 1].path), 0, 0};
  return {};
}

void CodeMap::select(QString key) {
  selected_.clear();
  expand_->hide();
  source_->hide();
  hops_->hide();
  copy_->hide();
  title_->setText(tr("Explore the map"));
  detail_->setText(tr("Select a node to inspect its calls. Arrows point from caller to callee."));
  detail_->setToolTip({});
  listLinks(key);
  if (!graph_ || key.isEmpty()) return;
  for (const auto &node : canvas_->scene().nodes) {
    if (node.key != key) continue;
    selected_ = key;
    const auto loc = location();
    const bool function = node.kind == MapKind::function;
    title_->setText(node.title);
    const auto path = function ? tr("%1:%2:%3  ·  #%4").arg(loc.path).arg(loc.line)
                                            .arg(loc.column).arg(key.mid(2))
                               : loc.path.isEmpty() ? key.mid(2) : loc.path;
    detail_->setToolTip(path.toHtmlEscaped());
    const auto shortPath = QFontMetrics(detail_->font()).elidedText(path, Qt::ElideMiddle, 230);
    detail_->setText(tr("%1\n%2 in · %3 out · resolved").arg(shortPath).arg(node.incoming).arg(node.outgoing));
    const bool expandable = node.kind != MapKind::file || graph_->files[key.mid(2).toUInt() - 1].functions;
    expand_->setVisible(expandable);
    expand_->setText(function ? tr("Focus") : tr("Expand"));
    hops_->setVisible(function);
    source_->setVisible(!loc.path.isEmpty());
    copy_->setVisible(function);
    break;
  }
}

void CodeMap::listLinks(const QString &key) {
  links_->clear();
  const auto &scene = canvas_->scene();
  linksHeading_->setText(key.isEmpty() ? tr("MOST CONNECTED") : tr("VISIBLE CONNECTIONS"));
  struct Entry { int index, count; QString direction; };
  QVector<Entry> entries;
  if (key.isEmpty()) {
    for (int i = 0; i < scene.nodes.size(); ++i) {
      const auto &node = scene.nodes[i];
      entries.append({i, node.incoming + node.outgoing, {}});
    }
  } else {
    for (const auto &edge : scene.edges) {
      if (scene.nodes[edge.from].key == key)
        entries.append({edge.to, edge.count, edge.to == edge.from ? tr("↻") : tr("→")});
      else if (scene.nodes[edge.to].key == key)
        entries.append({edge.from, edge.count, tr("←")});
    }
  }
  std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    return a.count > b.count;
  });
  for (const auto &entry : entries) {
    const auto &node = scene.nodes[entry.index];
    const auto text = entry.direction.isEmpty() ? tr("%1   ·   %2 in / %3 out").arg(node.title)
                                                    .arg(node.incoming).arg(node.outgoing)
        : tr("%1   %2   ·   %3").arg(entry.direction, node.title).arg(entry.count);
    auto *item = new QListWidgetItem(text, links_);
    item->setToolTip(node.tooltip.toHtmlEscaped());
    item->setData(Qt::UserRole, node.key);
    if (!entry.direction.isEmpty())
      item->setForeground(QColor(entry.direction == tr("←") ? "#75D3C1" : "#E7B366"));
  }
  if (entries.isEmpty()) linksHeading_->setText(graph_ ? tr("NO VISIBLE CONNECTIONS") : QString{});
}

void CodeMap::remember() {
  if (history_.size() == 40) history_.removeFirst();
  history_.push_back({options_, selected_});
}

void CodeMap::activate(const QString &key) {
  select(key);
  if (selected_.isEmpty() || expand_->isHidden()) return;
  remember();
  options_.reveal.clear();
  if (selected_.startsWith("n:")) {
    options_.focus = selected_;
    options_.hops = hops_->currentData().toInt();
  } else {
    options_.expanded.insert(selected_);
    selected_.clear();
  }
  rebuild();
}

void CodeMap::search() {
  matches_->clear();
  const auto needle = find_->text().trimmed();
  if (!graph_ || needle.isEmpty()) return;
  auto add = [&](QString text, const QString &key) {
    auto *item = new QListWidgetItem(text, matches_);
    item->setData(Qt::UserRole, key);
    item->setToolTip(text.toHtmlEscaped());
  };
  // Match exact names first. Include coordinates for overloads and support
  // direct selection by #function_id even in a crowded namespace.
  const auto id = needle.startsWith('#') ? needle.mid(1).toUInt() : 0;
  const auto addFunction = [&](std::size_t i) {
    const auto &fn = graph_->functions[i];
    add(tr("%1 · %2:%3:%4").arg(QString::fromStdString(fn.name),
        QString::fromStdString(graph_->files[fn.file - 1].path)).arg(fn.line).arg(fn.column),
        QStringLiteral("n:%1").arg(i + 1));
  };
  if (id && id <= graph_->functions.size()) addFunction(id - 1);
  for (const bool exact : {true, false}) {
    if (id) break;
    for (std::size_t i = 0; i < graph_->functions.size() && matches_->count() < 40; ++i) {
      const auto &fn = graph_->functions[i];
      const auto name = QString::fromStdString(fn.name);
      if ((name.compare(needle, Qt::CaseInsensitive) == 0) == exact &&
          name.contains(needle, Qt::CaseInsensitive)) addFunction(i);
    }
    for (std::size_t i = 0; i < graph_->files.size() && matches_->count() < 40; ++i) {
      const auto path = QString::fromStdString(graph_->files[i].path);
      if ((path.compare(needle, Qt::CaseInsensitive) == 0) == exact &&
          path.contains(needle, Qt::CaseInsensitive))
        add(path, QStringLiteral("f:%1").arg(i + 1));
    }
  }
  if (matches_->count() == 0) {
    auto *empty = new QListWidgetItem(tr("No matches"), matches_);
    empty->setFlags(Qt::NoItemFlags);
  } else {
    matches_->setCurrentRow(0);
  }
  matches_->show();
}

void CodeMap::openMatch() {
  const auto *item = matches_->currentItem();
  if (!item) return;
  const auto key = item->data(Qt::UserRole).toString();
  if (key.isEmpty()) return;
  remember();
  options_ = {};
  selected_ = key;
  if (key.startsWith("n:")) {
    options_.focus = key;
    options_.hops = hops_->currentData().toInt();
  } else {
    options_.reveal = key;
    const auto path = location().path;
    for (auto slash = path.indexOf('/'); slash > 0; slash = path.indexOf('/', slash + 1))
      options_.expanded.insert("d:" + path.left(slash));
  }
  find_->clear();
  canvas_->setFocus();
  rebuild();
}
} // namespace sq::gui

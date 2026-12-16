#include "call_graph.hpp"

#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QMetaObject>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QThreadPool>
#include <QVBoxLayout>

#include <array>
#include <exception>
#include <optional>
#include <utility>

namespace sq::gui {
namespace {

constexpr std::int64_t pageSize = 8;
using Row = std::vector<Value>;

enum Direction { incoming, outgoing };

struct CallSite {
  QString name;
  Location definition;
  Location site;
  QString status;
};

struct Neighborhood {
  QString name;
  QString message;
  std::array<QString, 2> errors;
  std::array<std::vector<CallSite>, 2> sites;
  std::array<std::optional<std::int64_t>, 2> totals;
};

constexpr auto fromIncoming = R"sql(
FROM parameters AS p
CROSS JOIN argument_links AS l ON l.target_parameter_id = p.id
CROSS JOIN arguments AS a ON a.id = l.argument_id
WHERE p.function_id = :id
)sql";

QString stringCell(const Row &row, std::size_t column) {
  const auto *value = std::get_if<std::string>(&row.at(column));
  return value ? QString::fromStdString(*value) : QString{};
}

int integerCell(const Row &row, std::size_t column) {
  const auto *value = std::get_if<std::int64_t>(&row.at(column));
  return value ? static_cast<int>(*value) : 0;
}

QString statusLabel(const QString &status) {
  if (status == QStringLiteral("resolved")) {
    return QStringLiteral("Resolved");
  }
  if (status == QStringLiteral("ambiguous")) {
    return QStringLiteral("Ambiguous");
  }
  if (status == QStringLiteral("unsupported")) {
    return QStringLiteral("Unsupported");
  }
  if (status == QStringLiteral("unmapped")) {
    return QStringLiteral("No mapped arguments");
  }
  if (status == QStringLiteral("unresolved")) {
    return QStringLiteral("Unresolved");
  }
  return QStringLiteral("No argument evidence");
}

constexpr auto incomingPage = R"sql(
SELECT f.name, file.path, f.line, f.column, file.path, c.line, c.column, 'resolved'
FROM (
  SELECT DISTINCT a.call_id
)sql";

constexpr auto incomingPageTail = R"sql(
  ORDER BY a.call_id
  LIMIT :page OFFSET :offset
) AS sites
JOIN calls AS c ON c.id = sites.call_id
JOIN functions AS f ON f.id = c.function_id
JOIN files AS file ON file.id = f.file_id
ORDER BY c.id
)sql";

// All resolved arguments at a call site refer to the same function. The
// remaining argument links can be unmapped, so the definition takes priority.
constexpr auto outgoingPage = R"sql(
WITH sites AS (
  SELECT id, callee, line, column FROM calls WHERE function_id = :id
  ORDER BY line, id
  LIMIT :page OFFSET :offset
), evidence AS (
  SELECT s.id, MIN(p.function_id) AS target, MAX(l.status) AS status
  FROM sites AS s
  LEFT JOIN arguments AS a ON a.call_id = s.id
  LEFT JOIN argument_links AS l ON l.argument_id = a.id
  LEFT JOIN parameters AS p ON p.id = l.target_parameter_id
  GROUP BY s.id
)
SELECT COALESCE(f.name, s.callee), file.path, f.line, f.column,
       :path, s.line, s.column, CASE WHEN f.id IS NOT NULL THEN 'resolved' ELSE e.status END
FROM sites AS s
JOIN evidence AS e ON e.id = s.id
LEFT JOIN functions AS f ON f.id = e.target
LEFT JOIN files AS file ON file.id = f.file_id
ORDER BY s.line, s.id
)sql";

Neighborhood load(const QuerySnapshot &snapshot, const Location &location,
                  const std::array<std::int64_t, 2> &offsets) {
  Neighborhood result;
  try {
    auto reader = snapshot.reader();
    const auto origin = reader->query(R"sql(
SELECT f.id, f.name
FROM files AS file
JOIN functions AS f ON f.file_id = file.id
WHERE file.path = :path AND f.line = :line AND f.column = :column
LIMIT 2
)sql",
                                      {{"path", location.path.toStdString()},
                                       {"line", std::int64_t{location.line}},
                                       {"column", std::int64_t{location.column}}});
    if (origin.rows.size() != 1) {
      result.message = QStringLiteral("The selected definition is unavailable in this snapshot.");
      return result;
    }
    const auto &definition = origin.rows.front();
    const auto id = std::get<std::int64_t>(definition.at(0));
    result.name = stringCell(definition, 1);

    for (const auto direction : {incoming, outgoing}) {
      try {
        const Bindings identity{{"id", id}};
        const auto count =
            direction == incoming
                ? reader->query(std::string("SELECT COUNT(DISTINCT a.call_id) ") + fromIncoming,
                                identity)
                : reader->query("SELECT COUNT(*) FROM calls WHERE function_id = :id", identity);
        result.totals[direction] = std::get<std::int64_t>(count.rows.front().front());
        auto args = identity;
        args.emplace("page", pageSize);
        args.emplace("offset", offsets[direction]);
        Result page;
        if (direction == incoming) {
          page = reader->query(std::string(incomingPage) + fromIncoming + incomingPageTail, args);
        } else {
          args.emplace("path", location.path.toStdString());
          page = reader->query(outgoingPage, args);
        }
        if (page.truncated) {
          result.errors[direction] = QStringLiteral("Some call sites exceed the display limit.");
        }
        for (const auto &row : page.rows) {
          result.sites[direction].push_back(
              {stringCell(row, 0),
               {stringCell(row, 1), integerCell(row, 2), integerCell(row, 3)},
               {stringCell(row, 4), integerCell(row, 5), integerCell(row, 6)},
               stringCell(row, 7)});
        }
      } catch (const std::exception &error) {
        result.errors[direction] = QString::fromUtf8(error.what());
      }
    }
  } catch (const std::exception &error) {
    result.message = QString::fromUtf8(error.what());
  }
  return result;
}

QString coordinate(const Location &location) {
  return QStringLiteral("%1:%2:%3").arg(location.path).arg(location.line).arg(location.column);
}

QLabel *label(const QString &text, QWidget *parent) {
  auto *result = new QLabel(text, parent);
  result->setTextFormat(Qt::PlainText);
  result->setWordWrap(true);
  return result;
}

QColor linkColor(const QPalette &palette) {
  return palette.color(QPalette::Window).lightness() < 128
             ? QColor(QStringLiteral("#e9af61"))
             : palette.color(QPalette::Link);
}

class Diagram final : public QWidget {
public:
  using QWidget::QWidget;
  QFrame *root = nullptr;
  std::array<std::vector<QFrame *>, 2> cards;

protected:
  void paintEvent(QPaintEvent *event) override {
    QWidget::paintEvent(event);
    if (!root) {
      return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto color = linkColor(palette());
    const auto muted = palette().color(QPalette::Mid);
    const auto rootBox = root->geometry();
    const auto branchY = rootBox.bottom() + 9;
    for (const auto direction : {incoming, outgoing}) {
      const auto &lane = cards[direction];
      if (lane.empty()) {
        continue;
      }
      const auto portX = rootBox.center().x() + (direction == incoming ? -15 : 15);
      const auto railX = lane.front()->geometry().left() - 12;
      const auto lastY = lane.back()->geometry().center().y();
      painter.setPen(QPen(color, 1.2));
      painter.drawPolyline(QPolygon{{portX, rootBox.bottom()}, {portX, branchY},
                                    {railX, branchY}, {railX, lastY}});
      if (direction == incoming) {
        painter.drawPolyline(QPolygon{{portX - 3, rootBox.bottom() + 5},
                                      {portX, rootBox.bottom() + 1},
                                      {portX + 3, rootBox.bottom() + 5}});
      }
      for (const auto *card : lane) {
        const auto edge = card->geometry().left();
        const auto y = card->geometry().center().y();
        const bool resolved = !card->property("graphUncertain").toBool();
        painter.setPen(QPen(resolved ? color : muted, 1.2,
                            resolved ? Qt::SolidLine : Qt::DashLine));
        painter.drawLine(railX, y, edge, y);
        painter.setPen(QPen(resolved ? color : muted, 1.2));
        const auto x = direction == incoming ? railX + 1 : edge - 1;
        const auto tail = x + (direction == incoming ? 4 : -4);
        painter.drawPolyline(QPolygon{{tail, y - 3}, {x, y}, {tail, y + 3}});
      }
    }
  }
};

} // namespace

class CallGraph::View final {
public:
  explicit View(CallGraph &owner) : owner_(owner) {
    owner_.setObjectName(QStringLiteral("callGraph"));
    auto *layout = new QVBoxLayout(&owner_);
    auto *coverage = label(
        QStringLiteral("One hop · Incoming calls require a resolved argument. Calls without "
                       "mapped arguments may have an unknown target."),
        &owner_);
    layout->addWidget(coverage);
    scroll_ = new QScrollArea(&owner_);
    scroll_->setObjectName(QStringLiteral("callGraphScroll"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    layout->addWidget(scroll_, 1);
    pool_.setMaxThreadCount(1);
    showMessage(QStringLiteral("Select a function to see its incoming and outgoing calls."));
  }

  ~View() { pool_.waitForDone(); }

  void setSnapshot(std::shared_ptr<const QuerySnapshot> snapshot) {
    if (snapshot_ != snapshot) {
      snapshot_ = std::move(snapshot);
      offsets_ = {};
      request();
    }
  }

  void selectFunction(const Location &location) {
    if (location_.path == location.path && location_.line == location.line &&
        location_.column == location.column) {
      return;
    }
    location_ = location;
    offsets_ = {};
    request();
  }

private:
  void showMessage(const QString &message) {
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *notice = label(message, page);
    notice->setObjectName(QStringLiteral("callGraphMessage"));
    notice->setAlignment(Qt::AlignCenter);
    layout->addWidget(notice);
    replace(page);
  }

  void replace(QWidget *page) {
    if (auto *old = scroll_->takeWidget()) {
      old->hide();
      old->deleteLater();
    }
    scroll_->setWidget(page);
  }

  void request() {
    ++revision_;
    if (!snapshot_ || location_.path.isEmpty() || location_.line <= 0 || location_.column <= 0) {
      showMessage(QStringLiteral("Select a function to see its incoming and outgoing calls."));
      return;
    }
    showMessage(QStringLiteral("Loading call graph…"));
    if (!running_) {
      dispatch();
    }
  }

  void dispatch() {
    running_ = true;
    pool_.start([this, snapshot = snapshot_, location = location_, offsets = offsets_,
                 revision = revision_] {
      auto result = load(*snapshot, location, offsets);
      QMetaObject::invokeMethod(
          &owner_,
          [this, result = std::move(result), revision] {
            running_ = false;
            if (revision == revision_) {
              render(result);
            } else if (snapshot_ && !location_.path.isEmpty() && location_.line > 0 &&
                       location_.column > 0) {
              dispatch();
            }
          },
          Qt::QueuedConnection);
    });
  }

  QLabel *sourceLink(const QString &text, const Location &location, QWidget *parent,
                     const QString &objectName) {
    auto *link = label({}, parent);
    link->setObjectName(objectName);
    link->setTextFormat(Qt::RichText);
    link->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    link->setFocusPolicy(Qt::StrongFocus);
    link->setText(QStringLiteral("<a href=\"source\" style=\"color:%1\">%2</a>")
                      .arg(linkColor(link->palette()).name(), text.toHtmlEscaped()));
    link->setToolTip(QStringLiteral("<qt>%1</qt>").arg(coordinate(location).toHtmlEscaped()));
    link->setAccessibleName(text);
    QObject::connect(link, &QLabel::linkActivated, &owner_, [this, location] {
      if (owner_.onSelected) {
        owner_.onSelected(location);
      }
    });
    return link;
  }

  QFrame *card(Diagram *diagram, const CallSite &site, bool root) {
    auto *frame = new QFrame(diagram);
    frame->setObjectName(root ? QStringLiteral("callGraphRoot") : QStringLiteral("callGraphSite"));
    frame->setFrameShape(root ? QFrame::StyledPanel : QFrame::Box);
    frame->setAutoFillBackground(true);
    frame->setBackgroundRole(root ? QPalette::AlternateBase : QPalette::Base);
    frame->setProperty("graphUncertain", site.status != QStringLiteral("resolved"));
    if (root) {
      frame->setMinimumWidth(180);
      frame->setMaximumWidth(440);
    }
    auto *layout = new QVBoxLayout(frame);
    layout->setContentsMargins(10, 7, 10, 7);
    layout->setSpacing(3);
    auto *name = label(site.name, frame);
    QFont font = name->font();
    font.setBold(true);
    name->setFont(font);
    name->setObjectName(QStringLiteral("callGraphSymbol"));
    layout->addWidget(name);
    auto *status = label(root ? QStringLiteral("Selected definition") : statusLabel(site.status),
                         frame);
    status->setObjectName(QStringLiteral("callGraphStatus"));
    layout->addWidget(status);
    if (!site.definition.path.isEmpty()) {
      layout->addWidget(sourceLink((root ? QString() : QStringLiteral("Definition · ")) +
                                        coordinate(site.definition),
                                    site.definition, frame, QStringLiteral("callGraphDefinition")));
    }
    if (!root) {
      layout->addWidget(sourceLink(QStringLiteral("Call site · ") + coordinate(site.site),
                                    site.site, frame, QStringLiteral("callGraphCallSite")));
    }
    return frame;
  }

  void render(const Neighborhood &result) {
    if (!result.message.isEmpty()) {
      showMessage(result.message);
      return;
    }
    auto *diagram = new Diagram;
    auto *layout = new QGridLayout(diagram);
    layout->setContentsMargins(6, 8, 6, 12);
    layout->setHorizontalSpacing(14);
    layout->setVerticalSpacing(6);
    layout->setColumnStretch(1, 1);
    layout->setColumnStretch(3, 1);
    layout->setColumnMinimumWidth(0, 7);
    layout->setColumnMinimumWidth(2, 7);
    diagram->root = card(diagram, {result.name, location_, {}, {}}, true);
    layout->addWidget(diagram->root, 0, 0, 1, 4, Qt::AlignHCenter);
    layout->setRowMinimumHeight(1, 13);

    for (const auto direction : {incoming, outgoing}) {
      const int col = direction == incoming ? 1 : 3;
      auto *heading = new QWidget(diagram);
      auto *bar = new QHBoxLayout(heading);
      bar->setContentsMargins(0, 0, 0, 0);
      const auto &sites = result.sites[direction];
      const auto total = result.totals[direction].value_or(0);
      const auto offset = offsets_[direction];
      auto caption =
          direction == incoming ? QStringLiteral("Incoming") : QStringLiteral("Outgoing");
      if (result.totals[direction]) {
        caption += QStringLiteral(" · %1").arg(total);
      }
      if (total > pageSize && !sites.empty()) {
        caption += QStringLiteral(" (%1–%2)")
                       .arg(offset + 1)
                       .arg(offset + static_cast<std::int64_t>(sites.size()));
      }
      auto *count = label(caption, heading);
      count->setObjectName(direction == incoming ? QStringLiteral("callGraphIncomingCount")
                                                 : QStringLiteral("callGraphOutgoingCount"));
      auto font = count->font();
      font.setBold(true);
      count->setFont(font);
      bar->addWidget(count, 1);
      if (total > pageSize) {
        addPageButton(bar, direction, -pageSize, offset > 0);
        addPageButton(bar, direction, pageSize, offset + pageSize < total);
      }
      layout->addWidget(heading, 2, col);
      int row = 3;
      if (!result.errors[direction].isEmpty()) {
        layout->addWidget(label(result.errors[direction], diagram), row++, col);
      } else if (sites.empty()) {
        layout->addWidget(label(direction == incoming ? QStringLiteral("No linked callers")
                                                      : QStringLiteral("No outgoing calls"),
                                diagram),
                          row++, col);
      }
      for (const auto &site : sites) {
        auto *node = card(diagram, site, false);
        diagram->cards[direction].push_back(node);
        layout->addWidget(node, row++, col);
      }
    }
    layout->setRowStretch(layout->rowCount(), 1);
    replace(diagram);
  }

  void addPageButton(QHBoxLayout *bar, Direction direction, std::int64_t delta, bool enabled) {
    auto *button = new QPushButton(delta < 0 ? QStringLiteral("‹") : QStringLiteral("›"));
    button->setObjectName(delta < 0 ? QStringLiteral("callGraphPrevious")
                                    : QStringLiteral("callGraphNext"));
    const auto action = delta < 0 ? QStringLiteral("Previous call sites")
                                  : QStringLiteral("Next call sites");
    button->setAccessibleName(action);
    button->setToolTip(action);
    button->setEnabled(enabled);
    bar->addWidget(button);
    QObject::connect(button, &QPushButton::clicked, &owner_, [this, direction, delta] {
      offsets_[direction] += delta;
      request();
    });
  }

  CallGraph &owner_;
  QScrollArea *scroll_ = nullptr;
  std::shared_ptr<const QuerySnapshot> snapshot_;
  Location location_;
  std::array<std::int64_t, 2> offsets_{};
  std::uint64_t revision_ = 0;
  bool running_ = false;
  QThreadPool pool_;
};

CallGraph::CallGraph(QWidget *parent) : QWidget(parent), view_(std::make_unique<View>(*this)) {}
CallGraph::~CallGraph() = default;

void CallGraph::setSnapshot(std::shared_ptr<const QuerySnapshot> snapshot) {
  view_->setSnapshot(std::move(snapshot));
}

void CallGraph::selectFunction(const Location &location) { view_->selectFunction(location); }

} // namespace sq::gui

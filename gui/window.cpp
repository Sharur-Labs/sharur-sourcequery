#include "window.hpp"

#include "query_workspace.hpp"
#include "call_graph.hpp"
#include "code_map.hpp"
#include "refresh_selection.hpp"
#include "repository_explorer.hpp"
#include "experiments.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPaintEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStringDecoder>
#include <QStyleFactory>
#include <QStyleOptionSpinBox>
#include <QStyledItemDelegate>
#include <QSyntaxHighlighter>
#include <QTabWidget>
#include <QTabBar>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTreeView>
#include <QThreadPool>
#include <atomic>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <optional>
#include <utility>

#if defined(Q_OS_UNIX)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace sq::gui {
namespace {

const QColor basalt(QStringLiteral("#111419"));
const QColor slate(QStringLiteral("#2A3038"));
const QColor inset(QStringLiteral("#1A1F26"));
const QColor edge(QStringLiteral("#3B444F"));
const QColor chalk(QStringLiteral("#F4F5F7"));
const QColor mist(QStringLiteral("#DCDFE4"));
const QColor ash(QStringLiteral("#8A919C"));
const QColor muted(QStringLiteral("#A3AAB5"));
const QColor ochre(QStringLiteral("#C9811F"));
const QColor ochreHover(QStringLiteral("#E09A3A"));
const QColor ochrePressed(QStringLiteral("#9A5F0E"));

QFont brandFont(const QString &family, int pixels, QFont fallback = QApplication::font()) {
  QFont font = QFontDatabase::hasFamily(family) ? QFont(family) : std::move(fallback);
  font.setPixelSize(pixels);
  return font;
}

QFont monoFont(int pixels = 13) {
  return brandFont(QStringLiteral("IBM Plex Mono"), pixels,
                   QFontDatabase::systemFont(QFontDatabase::FixedFont));
}

QFont captionFont() {
  auto font = monoFont(11);
  font.setCapitalization(QFont::AllUppercase);
  font.setLetterSpacing(QFont::PercentageSpacing, 112);
  return font;
}

QFont displayFont(int pixels, QFont::Weight weight = QFont::DemiBold) {
  auto font = brandFont(QStringLiteral("Bricolage Grotesque"), pixels);
  font.setWeight(weight);
  return font;
}

constexpr int argumentRole = Qt::UserRole + 1;
constexpr std::size_t maxExpandAllHops = 10000;
constexpr int maxPreviewBytes = 64 * 1024;
constexpr int previewRadius = 100;
constexpr auto utf8Bom = "\xEF\xBB\xBF";
constexpr int utf8BomBytes = 3;

QLabel *label(const QString &text, const QString &name = {}, QWidget *parent = nullptr) {
  auto *widget = new QLabel(text, parent);
  widget->setTextFormat(Qt::PlainText);
  widget->setObjectName(name);
  return widget;
}

QPushButton *button(const QString &text, const QString &name, QWidget *parent = nullptr) {
  auto *widget = new QPushButton(text, parent);
  widget->setObjectName(name);
  widget->setCursor(Qt::PointingHandCursor);
  return widget;
}

QWidget *field(const QString &name, QWidget *input) {
  auto *widget = new QWidget;
  auto *layout = new QVBoxLayout(widget);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(7);
  auto *caption = label(name, QStringLiteral("controlLabel"));
  caption->setFont(captionFont());
  caption->setBuddy(input);
  input->setAccessibleName(name);
  layout->addWidget(caption);
  layout->addWidget(input);
  return widget;
}

QString displayLocation(const Location &location) {
  if (location.path.isEmpty()) {
    return {};
  }
  auto value = location.path;
  if (location.line > 0) {
    value += QStringLiteral(":%1").arg(location.line);
    if (location.column > 0) {
      value += QStringLiteral(":%1").arg(location.column);
    }
  }
  return value;
}

QString displayStatus(QString status) {
  status.replace(u'_', u' ');
  if (!status.isEmpty()) {
    status[0] = status[0].toUpper();
  }
  return status;
}

QIcon drawIcon(const QString &name) {
  QPixmap pixmap(32, 32);
  pixmap.setDevicePixelRatio(2);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(muted, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  if (name == QStringLiteral("folder")) {
    const QPolygonF outline{{1.5, 4.5}, {6.3, 4.5}, {8.2, 6.4}, {14.5, 6.4},
                            {14.5, 13.3}, {1.5, 13.3}, {1.5, 4.5}};
    painter.drawPolyline(outline);
  } else if (name == QStringLiteral("play")) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(basalt);
    painter.drawPolygon(QPolygonF{{5, 2.6}, {13, 8}, {5, 13.4}});
  } else if (name == QStringLiteral("tree")) {
    painter.drawLine(QPointF(4, 3), QPointF(4, 12));
    painter.drawLine(QPointF(4, 6), QPointF(10, 6));
    painter.drawLine(QPointF(4, 12), QPointF(10, 12));
    painter.drawRect(QRectF(10, 4.5, 3, 3));
    painter.drawRect(QRectF(10, 10.5, 3, 3));
  } else {
    painter.drawLine(QPointF(1.5, 3), QPointF(14.5, 3));
    painter.drawLine(QPointF(4, 8), QPointF(14.5, 8));
    painter.drawLine(QPointF(7, 13), QPointF(14.5, 13));
  }
  return QIcon(pixmap);
}

QIcon appIcon() {
  QPixmap pixmap(160, 160);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.scale(1.6, 1.6);
  painter.setPen(Qt::NoPen);
  painter.setBrush(ochre);
  painter.drawPolygon(QPolygonF{{4, 18}, {4, 82}, {40, 66}, {96, 54}, {96, 46}, {40, 34}});
  return QIcon(pixmap);
}

struct SourceExcerpt {
  QByteArray bytes;
  QByteArray digest;
  int skippedLines = 0;
};

std::optional<SourceExcerpt> readIndexedSource(const QString &absolute, int line,
                                                const std::atomic_bool &cancelled) {
  QFile file(absolute);
#if defined(Q_OS_UNIX)
  // Open from a directory descriptor and resolve each component without following symlinks.
  const auto components = absolute.split(u'/', Qt::SkipEmptyParts);
  int descriptor = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  for (qsizetype index = 0; descriptor >= 0 && index < components.size(); ++index) {
    const bool last = index + 1 == components.size();
    const int flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | (last ? 0 : O_DIRECTORY);
    const auto name = QFile::encodeName(components.at(index));
    const int next = ::openat(descriptor, name.constData(), flags);
    ::close(descriptor);
    descriptor = next;
  }
  if (descriptor < 0) {
    return std::nullopt;
  }
  struct stat info {};
  if (::fstat(descriptor, &info) != 0 || !S_ISREG(info.st_mode) ||
      !file.open(descriptor, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
    ::close(descriptor);
    return std::nullopt;
  }
#else
  if (!file.open(QIODevice::ReadOnly)) {
    return std::nullopt;
  }
#endif
  // Hash the complete snapshot, retaining only the chunks around the requested
  // line. One preceding chunk covers the maximum visible context before it.
  QCryptographicHash hash(QCryptographicHash::Sha256);
  SourceExcerpt result;
  QByteArray previous;
  int remaining = std::max(1, line) - 1;
  bool found = false;
  constexpr qsizetype chunkSize = maxPreviewBytes + 2;
  while (!file.atEnd()) {
    if (cancelled.load(std::memory_order_relaxed)) {
      return std::nullopt;
    }
    const auto chunk = file.read(chunkSize);
    if (chunk.isEmpty() || file.error() != QFileDevice::NoError) {
      return std::nullopt;
    }
    hash.addData(chunk);
    if (!found) {
      const auto breaks = static_cast<int>(chunk.count('\n'));
      if (remaining > breaks) {
        remaining -= breaks;
        result.skippedLines += static_cast<int>(previous.count('\n'));
        previous = chunk;
        continue;
      }
      found = true;
      result.bytes = std::move(previous);
      // The first retained chunk might start inside a multibyte character.
      if (result.skippedLines > 0 && !result.bytes.isEmpty()) {
        const auto end = result.bytes.indexOf('\n');
        if (end >= 0) {
          result.bytes.remove(0, end + 1);
          ++result.skippedLines;
        }
      }
    }
    if (result.bytes.size() < 4 * chunkSize) {
      result.bytes += chunk;
    }
  }
  result.digest = hash.result();
  return result;
}

class SourceHighlighter final : public QSyntaxHighlighter {
public:
  explicit SourceHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}

  void setLanguage(const QString &language) {
    const auto comment = language == QStringLiteral("python") ? QStringLiteral("#[^\\n]*")
                                                              : QStringLiteral("//[^\\n]*");
    tokens_.setPattern(QStringLiteral(R"rx((%1)|("(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'|`(?:[^`\\]|\\.)*`)|(\b(?:as|async|await|break|case|catch|class|const|continue|def|else|enum|export|false|fn|for|from|func|function|if|import|in|let|match|new|null|nullptr|package|pub|return|static|struct|switch|throw|true|try|type|using|var|void|while)\b))rx").arg(comment));
  }

protected:
  void highlightBlock(const QString &text) override {
    constexpr qsizetype maxHighlightedCharacters = 2048;
    auto matches = tokens_.globalMatch(text.left(maxHighlightedCharacters));
    while (matches.hasNext()) {
      const auto match = matches.next();
      const auto color = match.capturedStart(1) >= 0 ? ash : (match.capturedStart(2) >= 0 ? mist : chalk);
      setFormat(static_cast<int>(match.capturedStart()), static_cast<int>(match.capturedLength()), color);
    }
  }

private:
  QRegularExpression tokens_;
};

class StepSpinBox final : public QSpinBox {
public:
  using QSpinBox::QSpinBox;

protected:
  void paintEvent(QPaintEvent *event) override {
    QSpinBox::paintEvent(event);
    QStyleOptionSpinBox appearance;
    initStyleOption(&appearance);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto arrow = [&](QStyle::SubControl button, StepEnabledFlag step, int direction) {
      const auto point = style()->subControlRect(QStyle::CC_SpinBox, &appearance, button, this).center();
      painter.setPen(QPen(appearance.stepEnabled.testFlag(step) ? mist : ash, 1.15,
                          Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPolyline(QPolygon{{point.x() - 3, point.y() - direction},
                                    {point.x(), point.y() + 2 * direction},
                                    {point.x() + 3, point.y() - direction}});
    };
    arrow(QStyle::SC_SpinBoxUp, StepUpEnabled, -1);
    arrow(QStyle::SC_SpinBoxDown, StepDownEnabled, 1);
  }
};

class TraceTree final : public QTreeView {
public:
  using QTreeView::QTreeView;

protected:
  void drawBranches(QPainter *painter, const QRect &rect, const QModelIndex &index) const override {
    const bool selected = selectionModel()->isSelected(index);
    const auto &background = selected ? edge : inset;
    painter->save();
    painter->fillRect(rect, background);
    painter->setPen(edge);
    const int middle = rect.center().y();
    const int stem = rect.right() - indentation() / 2;
    int x = stem;
    for (auto branch = index; branch.isValid(); branch = branch.parent(), x -= indentation()) {
      const auto parent = branch.parent();
      const bool hasSibling = branch.row() + 1 < model()->rowCount(parent);
      if (branch == index && parent.isValid()) {
        painter->drawLine(x, rect.top(), x, hasSibling ? rect.bottom() : middle);
        painter->drawLine(x, middle, rect.right() - 2, middle);
      } else if (hasSibling) {
        painter->drawLine(x, rect.top(), x, rect.bottom());
      }
    }
    if (model()->hasChildren(index)) {
      painter->fillRect(QRect(stem - 5, middle - 5, 11, 11), background);
      painter->setRenderHint(QPainter::Antialiasing);
      painter->setPen(QPen(mist, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      if (isExpanded(index)) {
        painter->drawPolyline(QPolygon{{stem - 3, middle - 2}, {stem, middle + 1}, {stem + 3, middle - 2}});
      } else {
        painter->drawPolyline(QPolygon{{stem - 1, middle - 3}, {stem + 2, middle}, {stem - 1, middle + 3}});
      }
    }
    painter->restore();
  }
};

class TraceDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
    auto size = QStyledItemDelegate::sizeHint(option, index);
    size.setHeight(43);
    return size;
  }

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    QStyleOptionViewItem appearance(option);
    initStyleOption(&appearance, index);
    appearance.text.clear();
    const QStyle *style = appearance.widget ? appearance.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &appearance, painter, appearance.widget);
    painter->save();
    painter->setClipRect(option.rect);
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(edge);
    painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());

    auto area = option.rect.adjusted(10, 0, -7, -1);
    const auto value = index.data().toString();
    const auto font = monoFont();
    if (index.column() == 2 && !value.isEmpty()) {
      const auto statusFont = monoFont(11);
      painter->setFont(statusFont);
      const auto width = QFontMetrics(statusFont).horizontalAdvance(value) + 14;
      const QRect pill(area.left(), area.center().y() - 11, std::min(width, area.width()), 23);
      painter->setPen(Qt::NoPen);
      painter->setBrush(slate);
      painter->drawRoundedRect(pill, 3, 3);
      painter->setPen(mist);
      painter->drawText(pill, Qt::AlignCenter, value);
    } else if (index.column() == 0) {
      painter->setFont(font);
      painter->setPen(chalk);
      const QFontMetrics metrics(font);
      const auto detail = index.data(argumentRole).toString();
      const auto display = metrics.elidedText(value, Qt::ElideRight, area.width());
      painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, display);
      if (!detail.isEmpty() && value == display) {
        area.setLeft(area.left() + metrics.horizontalAdvance(display) + 12);
        if (area.width() > 15) {
          painter->setPen(muted);
          painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
                            metrics.elidedText(detail, Qt::ElideRight, area.width()));
        }
      }
    } else {
      painter->setFont(font);
      painter->setPen(muted);
      painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
                        QFontMetrics(font).elidedText(value, Qt::ElideMiddle, area.width()));
    }
    painter->restore();
  }
};

} // namespace

class ExplorerTraceModel final : public TraceTreeModel {
public:
  explicit ExplorerTraceModel(QObject *parent)
      : TraceTreeModel({QStringLiteral("Call / parameter"), QStringLiteral("Source location"),
                        QStringLiteral("Status")}, parent) {}

  void show(std::optional<TraceResult> trace) {
    beginResetModel();
    trace_ = std::move(trace);
    build(trace_ ? &trace_->rows : nullptr, nullptr, true);
    endResetModel();
  }

  [[nodiscard]] std::size_t hops() const { return trace_ ? trace_->rows.rows.size() : 0; }

  [[nodiscard]] TraceNode traceNode(const QModelIndex &index) const {
    const auto &entry = node(index);
    return entry.kind == Kind::origin ? trace_->origin() : trace_->hop(entry.row);
  }

  QVariant data(const QModelIndex &index, int role) const override {
    if (!index.isValid() || !trace_) return {};
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole &&
        role != argumentRole && role != Qt::AccessibleTextRole) return {};
    const auto &entry = node(index);
    const auto item = entry.kind == Kind::origin ? trace_->origin()
        : trace_->hop(entry.row, TraceResult::Detail::summary);
    if (index.column() == 0) {
      if (role == Qt::DisplayRole) return item.name;
      if (item.argument.isEmpty()) return {};
      if (role == argumentRole) return QStringLiteral("←  %1").arg(item.argument);
      return QStringLiteral("%1 ← argument %2: %3").arg(item.name).arg(item.argumentPosition).arg(item.argument);
    }
    if (index.column() == 1 && (role == Qt::DisplayRole || role == Qt::ToolTipRole)) {
      return displayLocation(item.location);
    }
    if (index.column() == 2 && role == Qt::DisplayRole) return displayStatus(item.status);
    return {};
  }

private:
  std::optional<TraceResult> trace_;
};

class SourceView final : public QPlainTextEdit {
public:
  explicit SourceView(QWidget *parent = nullptr) : QPlainTextEdit(parent) {
    setObjectName(QStringLiteral("sourcePreview"));
    setAccessibleName(QStringLiteral("Source preview"));
    setReadOnly(true);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    const auto fixed = monoFont();
    setFont(fixed);
    setTabStopDistance(QFontMetricsF(fixed).horizontalAdvance(u' ') * 4);
    setViewportMargins(0, 0, 0, 0);
    gutter_ = new Gutter(this);
    highlighter_ = new SourceHighlighter(document());
    connect(this, &QPlainTextEdit::blockCountChanged, this, [this] { updateGutter(); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &area, int dy) {
      if (dy != 0) {
        gutter_->scroll(0, dy);
      } else {
        gutter_->update(0, area.y(), gutter_->width(), area.height());
      }
      if (area.contains(viewport()->rect())) {
        updateGutter();
      }
    });
    showMessage(QStringLiteral("Select a call to preview its source."));
  }

  ~SourceView() override {
    cancelRead();
    reads_.waitForDone();
  }

  void cancelRead() {
    if (pending_) {
      pending_->store(true, std::memory_order_relaxed);
      pending_.reset();
    }
  }

  void load(const QString &absolute, const Location &location, const File &file, bool background) {
    showMessage(QStringLiteral("Reading source…"));
    pending_ = std::make_shared<std::atomic_bool>(false);
    auto render = [this, token = pending_, location, digest = file.digest,
                   language = file.language](std::optional<SourceExcerpt> excerpt) {
      if (token != pending_) {
        return;
      }
      pending_.reset();
      if (!excerpt) {
        showMessage(QStringLiteral("The indexed file could not be read."));
      } else if (!digest.isEmpty() && excerpt->digest != digest) {
        showMessage(QStringLiteral("Source changed. Reopen the folder to refresh the index."));
      } else {
        showFile(std::move(excerpt->bytes), language, excerpt->skippedLines);
        highlightLine(location.line, location.column);
      }
    };
    if (!background) {
      render(readIndexedSource(absolute, location.line, *pending_));
      return;
    }
    reads_.setMaxThreadCount(1);
    reads_.clear();
    reads_.start([this, absolute, line = location.line, token = pending_, render] {
      auto result = readIndexedSource(absolute, line, *token);
      QMetaObject::invokeMethod(this, [render, result = std::move(result)]() mutable {
        render(std::move(result));
      }, Qt::QueuedConnection);
    });
  }

  void showMessage(const QString &message) {
    cancelRead();
    source_.clear();
    lineOffsets_.clear();
    setUnavailable(message);
  }

  void showFile(QByteArray source, const QString &language, int skippedLines) {
    if (source.isEmpty()) {
      showMessage(QStringLiteral("The indexed file is empty."));
      return;
    }
    skippedLines_ = skippedLines;
    source_ = std::move(source);
    lineOffsets_.clear();
    lineOffsets_.push_back(0);
    for (qsizetype offset = source_.indexOf('\n'); offset >= 0;
         offset = source_.indexOf('\n', offset + 1)) {
      lineOffsets_.push_back(static_cast<int>(offset + 1));
    }
    firstRenderedLine_ = -1;
    pastRenderedLine_ = -1;
    highlighter_->setLanguage(language);
  }

  void highlightLine(int sourceLine, int sourceColumn) {
    if (lineOffsets_.empty()) {
      return;
    }
    const int line = sourceLine > 0 ? sourceLine - 1 - skippedLines_ : 0;
    if (line < 0 || line >= static_cast<int>(lineOffsets_.size())) {
      setUnavailable(QStringLiteral("The source location is unavailable."));
      return;
    }
    if (line < firstRenderedLine_ || line >= pastRenderedLine_) {
      renderExcerpt(line);
    }
    if (!sourceVisible_) {
      return;
    }
    const auto block = document()->findBlockByNumber(line - firstRenderedLine_);
    auto cursor = QTextCursor(block);
    if (sourceLine > 0) {
      const int begin = lineOffsets_[static_cast<std::size_t>(line)];
      const int rawColumn = std::clamp(sourceColumn - 1, 0, lineEnd(line) - begin);
      const auto prefix = QByteArrayView(source_).sliced(begin, rawColumn);
      const auto utf16Column = decode(prefix, line + skippedLines_ == 0).size();
      cursor.setPosition(block.position() + std::min<qsizetype>(utf16Column, block.length() - 1));
      QTextEdit::ExtraSelection highlight;
      highlight.format.setBackground(slate);
      highlight.format.setProperty(QTextFormat::FullWidthSelection, true);
      highlight.cursor = cursor;
      setExtraSelections({highlight});
    } else {
      setExtraSelections({});
    }
    highlightedLine_ = sourceLine;
    setTextCursor(cursor);
    centerCursor();
    gutter_->update();
  }

protected:
  void resizeEvent(QResizeEvent *event) override {
    QPlainTextEdit::resizeEvent(event);
    updateGutter();
  }

private:
  class Gutter final : public QWidget {
  public:
    explicit Gutter(SourceView *view) : QWidget(view), view_(view) {}

  protected:
    void paintEvent(QPaintEvent *event) override { view_->paintGutter(event); }

  private:
    SourceView *view_;
  };

  static QString decode(QByteArrayView bytes, bool fromStart) {
    if (fromStart && bytes.startsWith(utf8Bom)) {
      bytes = bytes.sliced(utf8BomBytes);
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::ConvertInitialBom);
    return decoder(bytes);
  }

  int lineEnd(int line) const {
    const int next = line + 1;
    if (next == static_cast<int>(lineOffsets_.size())) {
      return static_cast<int>(source_.size());
    }
    const int newline = lineOffsets_[static_cast<std::size_t>(next)] - 1;
    return newline > lineOffsets_[static_cast<std::size_t>(line)] && source_.at(newline - 1) == '\r'
               ? newline - 1
               : newline;
  }

  void setUnavailable(const QString &message) {
    firstRenderedLine_ = -1;
    pastRenderedLine_ = -1;
    sourceVisible_ = false;
    clear();
    setPlaceholderText(message);
    setToolTip({});
    setExtraSelections({});
    updateGutter();
  }

  void renderExcerpt(int line) {
    int first = line;
    int last = line;
    if (lineEnd(line) - lineOffsets_[static_cast<std::size_t>(line)] > maxPreviewBytes) {
      setUnavailable(QStringLiteral("This line exceeds the source preview limit."));
      return;
    }
    const int finalLine = static_cast<int>(lineOffsets_.size()) - 1;
    for (int distance = 1; distance <= previewRadius; ++distance) {
      const int previous = line - distance;
      const int next = line + distance;
      if (previous >= 0 && lineEnd(last) - lineOffsets_[static_cast<std::size_t>(previous)] <= maxPreviewBytes) {
        first = previous;
      }
      if (next <= finalLine && lineEnd(next) - lineOffsets_[static_cast<std::size_t>(first)] <= maxPreviewBytes) {
        last = next;
      }
    }
    const int begin = lineOffsets_[static_cast<std::size_t>(first)];
    auto excerpt = decode(QByteArrayView(source_).sliced(begin, lineEnd(last) - begin), first + skippedLines_ == 0);
    // Qt interprets these characters as line breaks. Keep them visible inline so the
    // document uses the same LF-based line numbers and UTF-16 columns as the preview cursor.
    excerpt.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    excerpt.replace(u'\r', u'\u240d');
    excerpt.replace(u'\u2028', u'\u2424');
    excerpt.replace(u'\u2029', u'\u00b6');
    firstRenderedLine_ = first;
    pastRenderedLine_ = last + 1;
    sourceVisible_ = true;
    setPlaceholderText({});
    setToolTip(first + skippedLines_ > 0 || last < finalLine
                   ? QStringLiteral("Source excerpt · lines %1–%2").arg(first + skippedLines_ + 1).arg(last + skippedLines_ + 1)
                   : QString{});
    setPlainText(excerpt);
    updateGutter();
  }

  void updateGutter() {
    if (!gutter_) {
      return;
    }
    const auto digits = std::max<qsizetype>(2, QString::number(lineOffsets_.size() + skippedLines_).size());
    const auto width = sourceVisible_ ? 20 + static_cast<int>(digits) * fontMetrics().horizontalAdvance(u'0') : 0;
    if (viewportMargins().left() != width) {
      setViewportMargins(width, 0, 0, 0);
    }
    const auto contents = contentsRect();
    gutter_->setGeometry(contents.left(), contents.top(), width, contents.height());
    gutter_->setVisible(sourceVisible_);
    gutter_->update();
  }

  void paintGutter(QPaintEvent *event) {
    QPainter painter(gutter_);
    painter.fillRect(event->rect(), basalt);
    painter.setFont(font());
    auto block = firstVisibleBlock();
    auto number = block.blockNumber() + firstRenderedLine_ + skippedLines_;
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    while (block.isValid() && top <= event->rect().bottom()) {
      const auto height = qRound(blockBoundingRect(block).height());
      if (block.isVisible() && top + height >= event->rect().top()) {
        const bool active = number + 1 == highlightedLine_;
        if (active) {
          painter.fillRect(0, top, gutter_->width(), height, slate);
        }
        painter.setPen(active ? chalk : muted);
        painter.drawText(0, top, gutter_->width() - 9, height, Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(number + 1));
      }
      top += height;
      block = block.next();
      ++number;
    }
  }

  Gutter *gutter_ = nullptr;
  SourceHighlighter *highlighter_ = nullptr;
  QThreadPool reads_;
  std::shared_ptr<std::atomic_bool> pending_;
  int skippedLines_ = 0;
  QByteArray source_;
  std::vector<int> lineOffsets_;
  int firstRenderedLine_ = -1;
  int pastRenderedLine_ = -1;
  bool sourceVisible_ = false;
  int highlightedLine_ = 0;
};

Window::Window(std::unique_ptr<Backend> backend, QWidget *parent)
    : QMainWindow(parent), backend_(std::move(backend)), worker_(new QObject) {
  worker_->moveToThread(&workerThread_);
  connect(&workerThread_, &QThread::finished, worker_, &QObject::deleteLater);
  workerThread_.start();
  buildUi();
}

Window::~Window() {
  if (indexCancellation_) {
    indexCancellation_->cancel();
  }
  workerThread_.quit();
  workerThread_.wait();
}

void Window::closeEvent(QCloseEvent *event) {
  cancelIndex();
  QMainWindow::closeEvent(event);
}

void Window::buildUi() {
  setWindowTitle(QStringLiteral("Sharur Sourcequery"));
  setWindowIcon(appIcon());
  setMinimumSize(960, 620);
  resize(1260, 816);

  auto *central = new QWidget;
  central->setObjectName(QStringLiteral("application"));
  auto *main = new QVBoxLayout(central);
  main->setContentsMargins(0, 0, 0, 0);
  main->setSpacing(0);
  setCentralWidget(central);

  auto *masthead = new QFrame;
  masthead->setObjectName(QStringLiteral("masthead"));
  auto *head = new QHBoxLayout(masthead);
  head->setContentsMargins(23, 14, 23, 14);
  head->setSpacing(12);
  auto *brandMark = label({});
  brandMark->setPixmap(windowIcon().pixmap(QSize(39, 39), devicePixelRatioF()));
  auto *wordmark = label(QStringLiteral("SHARUR"), QStringLiteral("brandTitle"));
  auto wordmarkFont = displayFont(23, QFont::Bold);
  wordmarkFont.setLetterSpacing(QFont::PercentageSpacing, 104);
  wordmark->setFont(wordmarkFont);
  wordmark->setAccessibleName(QStringLiteral("Sharur"));
  auto *brandRule = new QFrame;
  brandRule->setObjectName(QStringLiteral("brandRule"));
  brandRule->setFixedSize(1, 23);
  auto *title = label(QStringLiteral("Sourcequery"), QStringLiteral("productTitle"));
  title->setFont(displayFont(17));
  head->addWidget(brandMark);
  head->addWidget(wordmark);
  head->addWidget(brandRule);
  head->addWidget(title);
  head->addStretch();
  workspaceLabel_ = label(QStringLiteral("No folder open"), QStringLiteral("workspaceLabel"));
  workspaceLabel_->setFont(monoFont(12));
  workspaceLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  head->addWidget(workspaceLabel_);
  openButton_ = button(QStringLiteral("Open folder"), QStringLiteral("openFolder"));
  openButton_->setIcon(drawIcon(QStringLiteral("folder")));
  openButton_->setToolTip(QStringLiteral("Open a source folder (Ctrl+O)"));
  head->addWidget(openButton_);
  reloadButton_ = button(QStringLiteral("Reload"), QStringLiteral("reloadWorkspace"));
  reloadButton_->setToolTip(QStringLiteral("Refresh the index for the open folder (Ctrl+R)"));
  head->addWidget(reloadButton_);
  cancelIndexButton_ = button(QStringLiteral("Cancel indexing"), QStringLiteral("cancelIndex"));
  head->addWidget(cancelIndexButton_);
  main->addWidget(masthead);

  workspaceTabs_ = new QTabWidget;
  workspaceTabs_->setObjectName(QStringLiteral("workspaceTabs"));
  workspaceTabs_->setDocumentMode(true);
  workspaceTabs_->tabBar()->setDrawBase(false);
  main->addWidget(workspaceTabs_, 1);
  auto *workspaceArea = new QWidget;
  auto *body = new QVBoxLayout(workspaceArea);
  body->setContentsMargins(22, 18, 22, 16);
  body->setSpacing(16);
  workspaceTabs_->addTab(workspaceArea, QStringLiteral("Trace explorer"));

  auto *controls = new QFrame;
  controls->setObjectName(QStringLiteral("traceControls"));
  auto *controlRow = new QHBoxLayout(controls);
  controlRow->setContentsMargins(15, 11, 15, 13);
  controlRow->setSpacing(12);
  fileBox_ = new QComboBox;
  fileBox_->setObjectName(QStringLiteral("fileSelector"));
  fileBox_->setPlaceholderText(QStringLiteral("Choose a file"));
  fileBox_->setMinimumContentsLength(10);
  fileBox_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  functionBox_ = new QComboBox;
  functionBox_->setObjectName(QStringLiteral("functionSelector"));
  functionBox_->setPlaceholderText(QStringLiteral("Choose a function"));
  functionBox_->setMinimumContentsLength(9);
  functionBox_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  parameterBox_ = new QComboBox;
  parameterBox_->setObjectName(QStringLiteral("parameterSelector"));
  parameterBox_->setPlaceholderText(QStringLiteral("Choose a parameter"));
  parameterBox_->setMinimumContentsLength(8);
  parameterBox_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  runButton_ = button(QStringLiteral("Run trace"), QStringLiteral("runTrace"));
  runButton_->setIcon(drawIcon(QStringLiteral("play")));
  runButton_->setMinimumWidth(116);
  runButton_->setToolTip(QStringLiteral("Run the parameter trace (Ctrl+Enter)"));
  controlRow->addWidget(field(QStringLiteral("File"), fileBox_), 5);
  controlRow->addWidget(field(QStringLiteral("Function"), functionBox_), 4);
  controlRow->addWidget(field(QStringLiteral("Parameter"), parameterBox_), 3);
  controlRow->addWidget(runButton_, 0, Qt::AlignBottom);
  body->addWidget(controls);

  auto *splitter = new QSplitter(Qt::Horizontal);
  splitter->setObjectName(QStringLiteral("traceSplitter"));
  splitter->setChildrenCollapsible(false);
  splitter->setHandleWidth(13);
  body->addWidget(splitter, 1);

  auto *treePanel = new QFrame;
  treePanel->setObjectName(QStringLiteral("treePanel"));
  treePanel->setMinimumWidth(490);
  auto *treeLayout = new QVBoxLayout(treePanel);
  treeLayout->setContentsMargins(0, 0, 0, 0);
  treeLayout->setSpacing(0);
  auto *treeHeader = new QFrame;
  treeHeader->setObjectName(QStringLiteral("panelHeader"));
  auto *treeHeading = new QHBoxLayout(treeHeader);
  treeHeading->setContentsMargins(14, 8, 11, 8);
  treeHeading->setSpacing(9);
  auto *treeIcon = label({});
  treeIcon->setPixmap(drawIcon(QStringLiteral("tree")).pixmap(16));
  treeHeading->addWidget(treeIcon);
  auto *treeTitle = label(QStringLiteral("Call tree"), QStringLiteral("panelTitle"));
  treeTitle->setFont(displayFont(16));
  treeHeading->addWidget(treeTitle);
  treeCount_ = label({}, QStringLiteral("panelMeta"));
  treeCount_->setFont(monoFont(11));
  treeCount_->setMinimumWidth(78);
  treeHeading->addWidget(treeCount_);
  treeHeading->addStretch();
  expandButton_ = button(QStringLiteral("Expand all"), QStringLiteral("expandTree"));
  collapseButton_ = button(QStringLiteral("Collapse all"), QStringLiteral("collapseTree"));
  treeHeading->addWidget(expandButton_);
  treeHeading->addWidget(collapseButton_);
  treeLayout->addWidget(treeHeader);
  treeStack_ = new QStackedWidget;
  treeLayout->addWidget(treeStack_, 1);
  tree_ = new TraceTree;
  tree_->setObjectName(QStringLiteral("callTree"));
  tree_->setAccessibleName(QStringLiteral("Call tree"));
  traceModel_ = new ExplorerTraceModel(tree_);
  tree_->setModel(traceModel_);
  tree_->header()->setFont(captionFont());
  tree_->setUniformRowHeights(true);
  tree_->setIndentation(23);
  tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
  tree_->setAllColumnsShowFocus(true);
  tree_->setItemDelegate(new TraceDelegate(tree_));
  tree_->setContextMenuPolicy(Qt::CustomContextMenu);
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setMinimumSectionSize(88);
  tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
  tree_->header()->setSectionResizeMode(2, QHeaderView::Interactive);
  tree_->setColumnWidth(1, 171);
  tree_->setColumnWidth(2, 107);
  treeStack_->addWidget(tree_);

  treeMessage_ = new QWidget;
  auto *emptyLayout = new QVBoxLayout(treeMessage_);
  emptyLayout->setContentsMargins(24, 24, 24, 24);
  emptyLayout->setSpacing(10);
  emptyLayout->addStretch();
  treeMessageTitle_ = label({}, QStringLiteral("emptyTitle"));
  treeMessageTitle_->setFont(displayFont(23));
  treeMessageTitle_->setAlignment(Qt::AlignCenter);
  emptyLayout->addWidget(treeMessageTitle_);
  treeMessageBody_ = label({}, QStringLiteral("emptyBody"));
  treeMessageBody_->setWordWrap(true);
  treeMessageBody_->setMaximumWidth(360);
  treeMessageBody_->setAlignment(Qt::AlignCenter);
  emptyLayout->addWidget(treeMessageBody_, 0, Qt::AlignHCenter);
  treeMessageButton_ = button(QStringLiteral("Open folder"), QStringLiteral("openFolderFromEmpty"));
  treeMessageButton_->setIcon(drawIcon(QStringLiteral("folder")));
  emptyLayout->addWidget(treeMessageButton_, 0, Qt::AlignHCenter);
  emptyLayout->addStretch();
  treeStack_->addWidget(treeMessage_);
  splitter->addWidget(treePanel);

  auto *inspector = new QFrame;
  inspector->setObjectName(QStringLiteral("inspectorPanel"));
  inspector->setMinimumWidth(305);
  auto *inspectorLayout = new QVBoxLayout(inspector);
  inspectorLayout->setContentsMargins(0, 0, 0, 0);
  inspectorLayout->setSpacing(0);
  auto *inspectorHeader = new QFrame;
  inspectorHeader->setObjectName(QStringLiteral("panelHeader"));
  auto *inspectorHeading = new QHBoxLayout(inspectorHeader);
  inspectorHeading->setContentsMargins(14, 8, 11, 8);
  inspectorHeading->setSpacing(9);
  auto *inspectorIcon = label({});
  inspectorIcon->setPixmap(drawIcon(QStringLiteral("inspector")).pixmap(16));
  inspectorHeading->addWidget(inspectorIcon);
  auto *inspectorTitle = label(QStringLiteral("Inspector"), QStringLiteral("panelTitle"));
  inspectorTitle->setFont(displayFont(16));
  inspectorHeading->addWidget(inspectorTitle);
  inspectorHeading->addStretch();
  inspectKind_ = label({}, QStringLiteral("panelMeta"));
  inspectKind_->setFont(captionFont());
  inspectKind_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  inspectKind_->setMinimumWidth(125);
  inspectorHeading->addWidget(inspectKind_);
  inspectorHeader->setMinimumHeight(treeHeader->sizeHint().height());
  inspectorLayout->addWidget(inspectorHeader);

  inspectTitle_ = label({}, QStringLiteral("inspectTitle"));
  inspectTitle_->setFont(monoFont(16));
  inspectTitle_->setWordWrap(true);
  inspectTitle_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  inspectorLayout->addWidget(inspectTitle_);
  inspectDetails_ = new QTextBrowser;
  inspectDetails_->setObjectName(QStringLiteral("inspectDetails"));
  inspectDetails_->setAccessibleName(QStringLiteral("Trace node details"));
  inspectDetails_->setOpenLinks(false);
  inspectDetails_->setMinimumHeight(89);
  inspectDetails_->setMaximumHeight(146);
  inspectorLayout->addWidget(inspectDetails_);
  auto *sourceHeader = new QWidget;
  sourceHeader->setObjectName(QStringLiteral("sourceHeader"));
  auto *sourceHeading = new QHBoxLayout(sourceHeader);
  sourceHeading->setContentsMargins(12, 6, 12, 6);
  auto *sourceTitle = label(QStringLiteral("Source"), QStringLiteral("sourceTitle"));
  sourceTitle->setFont(captionFont());
  sourceHeading->addWidget(sourceTitle);
  sourceHeading->addStretch();
  sourceLocation_ = label({}, QStringLiteral("sourceLocation"));
  sourceLocation_->setFont(monoFont(11));
  sourceLocation_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  sourceLocation_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  sourceLocation_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  sourceHeading->addWidget(sourceLocation_, 1);
  inspectorLayout->addWidget(sourceHeader);
  sourceView_ = new SourceView;
  inspectorLayout->addWidget(sourceView_, 1);
  splitter->addWidget(inspector);
  splitter->setSizes({770, 420});
  splitter->setStretchFactor(0, 2);
  splitter->setStretchFactor(1, 1);

  auto *queryPreview = new QWidget;
  queryPreview->setObjectName(QStringLiteral("queryPreviewPanel"));
  auto *queryPreviewLayout = new QVBoxLayout(queryPreview);
  queryPreviewLayout->setContentsMargins(1, 1, 1, 1);
  queryPreviewLayout->setSpacing(0);
  auto *queryLocation = label(QStringLiteral("Source preview"), QStringLiteral("querySourceLocation"));
  queryLocation->setFont(monoFont(11));
  queryLocation->setTextInteractionFlags(Qt::TextSelectableByMouse);
  queryPreviewLayout->addWidget(queryLocation);
  auto *querySource = new SourceView;
  querySource->setObjectName(QStringLiteral("querySourcePreview"));
  queryPreviewLayout->addWidget(querySource, 1);
  const auto reload = [this] { if (!busy_ && !workspace_.root.isEmpty()) openWorkspace(workspace_.root); };
  queryWorkspace_ = new QueryWorkspace(queryPreview,
      [this, querySource, queryLocation](const Location &location, std::uint64_t generation) {
        if (generation != workspace_.generation && !location.path.isEmpty()) {
          queryLocation->setText(QStringLiteral("Source preview"));
          querySource->showMessage(QStringLiteral("Source belongs to an earlier index. Run the query again to open it."));
          return;
        }
        showSource(*querySource, *queryLocation, location);
      }, reload);
  workspaceTabs_->addTab(queryWorkspace_, QStringLiteral("Query workspace"));
  auto *repositoryTab = new QSplitter(Qt::Horizontal);
  repositoryTab->setObjectName(QStringLiteral("repositoryTab"));
  repository_ = new RepositoryExplorer(repositoryTab);
  auto *detail = new QSplitter(Qt::Vertical, repositoryTab);
  graph_ = new CallGraph(detail);
  auto *preview = new QWidget(detail);
  auto *previewLayout = new QVBoxLayout(preview);
  previewLayout->setContentsMargins(0, 0, 0, 0);
  repositoryLocation_ = label(QStringLiteral("Source preview"), QStringLiteral("repositoryLocation"));
  repositoryLocation_->setFont(monoFont(11));
  repositoryLocation_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  repositoryLocation_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  repositorySource_ = new SourceView;
  repositorySource_->setObjectName(QStringLiteral("repositorySource"));
  previewLayout->addWidget(repositoryLocation_);
  previewLayout->addWidget(repositorySource_, 1);
  repositoryTab->setSizes({355, 835});
  detail->setSizes({410, 210});
  repositoryTab->setStretchFactor(1, 1);
  const auto previewLocation = [this](const Location &location) {
    showSource(*repositorySource_, *repositoryLocation_, location);
  };
  repository_->onSelected = [this, previewLocation](const Location &location) {
    graph_->selectFunction(location.line > 0 ? location : Location{});
    previewLocation(location);
  };
  graph_->onSelected = previewLocation;
  workspaceTabs_->addTab(repositoryTab, QStringLiteral("Repository"));
  codeMap_ = new CodeMap(workspaceTabs_);
  codeMap_->onOpen = [this, repositoryTab](const Location &location) {
    if (repository_->selectLocation(location, true)) workspaceTabs_->setCurrentWidget(repositoryTab);
  };
  workspaceTabs_->addTab(codeMap_, QStringLiteral("Code map"));
  workspaceTabs_->addTab(makeExperiments(workspaceTabs_), QStringLiteral("Experiments"));
  connect(reloadButton_, &QPushButton::clicked, this, reload);
  connect(cancelIndexButton_, &QPushButton::clicked, this, &Window::cancelIndex);
  auto *reloadShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
  connect(reloadShortcut, &QShortcut::activated, this, reload);
  auto *queryShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_K), this);
  connect(queryShortcut, &QShortcut::activated, this, [this] {
    workspaceTabs_->setCurrentWidget(queryWorkspace_);
    queryWorkspace_->focusEditor();
  });
  connect(workspaceTabs_, &QTabWidget::currentChanged, this, [this] { updateActions(); });

  auto *foot = new QFrame;
  foot->setObjectName(QStringLiteral("statusBar"));
  auto *status = new QHBoxLayout(foot);
  status->setContentsMargins(22, 7, 22, 7);
  status->setSpacing(8);
  statusDot_ = label(QStringLiteral("●"), QStringLiteral("statusDot"));
  statusMessage_ = label({}, QStringLiteral("statusMessage"));
  statusMessage_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  statusMessage_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  statusFiles_ = label({}, QStringLiteral("statusFiles"));
  statusFiles_->setFont(monoFont(11));
  warningButton_ = button(QStringLiteral("Index warnings"), QStringLiteral("indexWarnings"));
  status->addWidget(statusDot_);
  status->addWidget(statusMessage_, 1);
  status->addWidget(warningButton_);
  status->addWidget(statusFiles_);
  main->addWidget(foot);
  warningButton_->hide();

  openShortcut_ = new QShortcut(QKeySequence::Open, this);
  traceShortcut_ = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
  copyShortcut_ = new QShortcut(QKeySequence::Copy, tree_);
  copyShortcut_->setContext(Qt::WidgetWithChildrenShortcut);
  connect(openShortcut_, &QShortcut::activated, this, &Window::chooseFolder);
  connect(traceShortcut_, &QShortcut::activated, this, &Window::runTrace);
  connect(copyShortcut_, &QShortcut::activated, this, &Window::copySelection);
  connect(openButton_, &QPushButton::clicked, this, &Window::chooseFolder);
  connect(treeMessageButton_, &QPushButton::clicked, this, &Window::chooseFolder);
  connect(fileBox_, &QComboBox::currentIndexChanged, this, &Window::populateFunctions);
  connect(functionBox_, &QComboBox::currentIndexChanged, this, &Window::populateParameters);
  connect(parameterBox_, &QComboBox::currentIndexChanged, this, &Window::invalidateTrace);
  connect(runButton_, &QPushButton::clicked, this, &Window::runTrace);
  connect(expandButton_, &QPushButton::clicked, this, [this] {
    if (traceModel_->hops() < maxExpandAllHops) {
      tree_->expandAll();
    } else {
      auto branch = tree_->currentIndex().siblingAtColumn(0);
      while (branch.isValid()) {
        if (traceModel_->hasChildren(branch)) {
          if (!tree_->isExpanded(branch)) {
            tree_->expand(branch);
            tree_->setCurrentIndex(branch);
            tree_->scrollTo(branch);
            break;
          }
          branch = traceModel_->index(0, 0, branch);
          continue;
        }
        auto next = branch.siblingAtRow(branch.row() + 1);
        while (!next.isValid() && branch.parent().isValid()) {
          branch = branch.parent();
          next = branch.siblingAtRow(branch.row() + 1);
        }
        branch = next;
      }
    }
  });
  connect(collapseButton_, &QPushButton::clicked, tree_, &QTreeView::collapseAll);
  connect(tree_->selectionModel(), &QItemSelectionModel::currentChanged, this, &Window::inspectNode);
  connect(tree_, &QTreeView::customContextMenuRequested, this, [this](const QPoint &point) {
    const auto item = tree_->indexAt(point);
    if (!item.isValid()) {
      return;
    }
    tree_->setCurrentIndex(item);
    QMenu menu(tree_);
    menu.addAction(QStringLiteral("Copy trace node"), this, &Window::copySelection);
    menu.exec(tree_->viewport()->mapToGlobal(point));
  });
  connect(warningButton_, &QPushButton::clicked, this, [this] {
    QMessageBox message(QMessageBox::Information, QStringLiteral("Index warnings"),
                        QStringLiteral("Some source files could not be fully indexed."),
                        QMessageBox::Ok, this);
    message.setDetailedText(workspace_.warnings);
    message.exec();
  });

  clearInspector();
  showTreeMessage(QStringLiteral("Open a source folder"),
                  QStringLiteral("Choose a file, function and parameter to follow its call arguments."),
                  true);
  setStatus(QStringLiteral("Ready to open a source folder"));
  updateActions();
}

void Window::chooseFolder() {
  if (busy_) {
    return;
  }
  const auto path = QFileDialog::getExistingDirectory(this, QStringLiteral("Open source folder"),
                                                      workspace_.root);
  if (!path.isEmpty()) {
    openWorkspace(path);
  }
}

void Window::openWorkspace(const QString &path) {
  if (busy_ || path.isEmpty()) {
    return;
  }
  indexCancellation_ = std::make_shared<IndexCancellation>();
  setBusy(true);
  setStatus(QStringLiteral("Indexing %1…").arg(QDir::toNativeSeparators(path)));
  QMetaObject::invokeMethod(worker_, [this, path, cancellation = indexCancellation_] {
    try {
      auto workspace = backend_->index(path, cancellation.get());
      QMetaObject::invokeMethod(this, [this, workspace = std::move(workspace)]() mutable {
        const bool restoreTrace = workspace_.root == workspace.root && !workspace_.files.empty();
        RefreshSelection selection;
        const auto location = repository_->selectedLocation();
        if (!location.path.isEmpty()) {
          selection.explorer = location;
        }
        selection.traceFile = fileBox_->currentIndex();
        selection.traceFunction = functionBox_->currentIndex();
        selection.traceParameter = parameterBox_->currentIndex();
        const auto restored = restoreRefreshSelection(workspace_, workspace, selection);
        graph_->selectFunction({});
        workspace_ = std::move(workspace);
        graph_->setSnapshot(backend_->snapshot());
        codeMap_->setSnapshot(backend_->snapshot());
        repository_->setWorkspace(workspace_);
        repositoryLocation_->setText(QStringLiteral("Source preview"));
        repositoryLocation_->setToolTip({});
        repositorySource_->showMessage(QStringLiteral("Select a file or function to view its source."));
        queryWorkspace_->setSnapshot(workspace_.generation, workspace_.coverage, backend_->snapshot());
        auto name = QFileInfo(workspace_.root).fileName();
        if (name.isEmpty()) {
          name = workspace_.root;
        }
        workspaceLabel_->setText(QFontMetrics(workspaceLabel_->font()).elidedText(name, Qt::ElideMiddle, 230));
        workspaceLabel_->setToolTip(QStringLiteral("%1 · index generation %2")
                                        .arg(QDir::toNativeSeparators(workspace_.root))
                                        .arg(workspace_.generation));
        const auto files = workspace_.files.size();
        statusFiles_->setText(files == 1 ? QStringLiteral("1 indexed file")
                                         : QStringLiteral("%1 indexed files").arg(files));
        warningButton_->setVisible(!workspace_.warnings.isEmpty());
        populateFiles();
        if (restoreTrace) {
          fileBox_->setCurrentIndex(restored.traceFile);
          functionBox_->setCurrentIndex(restored.traceFunction);
          parameterBox_->setCurrentIndex(restored.traceParameter);
        }
        const bool explorerStale = restored.explorerStale ||
                                   (restored.explorer && !repository_->selectLocation(*restored.explorer, true));
        finishIndex();
        QString status;
        if (workspace_.files.empty()) {
          status = QStringLiteral("No supported source files found");
        } else if (!workspace_.warnings.isEmpty()) {
          status = QStringLiteral("Index ready with warnings");
        } else {
          status = QStringLiteral("Index ready");
        }
        if (explorerStale) {
          status += QStringLiteral(" · Repository selection is stale");
        }
        if (restored.traceStale) {
          status += QStringLiteral(" · Trace selection is stale");
        }
        setStatus(status, !workspace_.warnings.isEmpty() || explorerStale || restored.traceStale);
      }, Qt::QueuedConnection);
    } catch (const std::exception &error) {
      const auto message = QString::fromUtf8(error.what());
      QMetaObject::invokeMethod(this, [this, message] {
        const bool cancelled = indexCancellation_->cancelled();
        finishIndex();
        if (cancelled) {
          setStatus(QStringLiteral("Indexing cancelled"));
          return;
        }
        setStatus(message, true);
        if (workspace_.root.isEmpty()) {
          showTreeMessage(QStringLiteral("Could not open folder"), message, true);
        }
      }, Qt::QueuedConnection);
    }
  }, Qt::QueuedConnection);
}

void Window::cancelIndex() {
  if (indexCancellation_ && indexCancellation_->cancel()) {
    updateActions();
    setStatus(QStringLiteral("Cancelling indexing…"));
  }
}

void Window::finishIndex() {
  indexCancellation_.reset();
  setBusy(false);
}

void Window::populateFiles() {
  const QSignalBlocker blocker(fileBox_);
  fileBox_->clear();
  int firstWithParameters = -1;
  for (const auto &file : workspace_.files) {
    if (firstWithParameters < 0 && std::any_of(file.functions.begin(), file.functions.end(),
        [](const Function &function) { return !function.parameters.empty(); })) {
      firstWithParameters = fileBox_->count();
    }
    fileBox_->addItem(file.path);
    fileBox_->setItemData(fileBox_->count() - 1, file.path, Qt::ToolTipRole);
  }
  fileBox_->setCurrentIndex(firstWithParameters >= 0 ? firstWithParameters : (fileBox_->count() > 0 ? 0 : -1));
  populateFunctions();
}

void Window::populateFunctions() {
  const QSignalBlocker blocker(functionBox_);
  const auto file = fileBox_->currentIndex();
  functionBox_->clear();
  int firstWithParameters = -1;
  if (file >= 0) {
    fileBox_->setToolTip(fileBox_->currentText());
    for (const auto &function : workspace_.files.at(static_cast<std::size_t>(file)).functions) {
      if (firstWithParameters < 0 && !function.parameters.empty()) {
        firstWithParameters = functionBox_->count();
      }
      const auto text = QStringLiteral("%1 · %2:%3")
                            .arg(function.name).arg(function.location.line).arg(function.location.column);
      functionBox_->addItem(text);
      functionBox_->setItemData(functionBox_->count() - 1, text, Qt::ToolTipRole);
    }
  }
  functionBox_->setCurrentIndex(firstWithParameters >= 0 ? firstWithParameters : (functionBox_->count() > 0 ? 0 : -1));
  populateParameters();
}

void Window::populateParameters() {
  const QSignalBlocker blocker(parameterBox_);
  const auto file = fileBox_->currentIndex();
  const auto function = functionBox_->currentIndex();
  parameterBox_->clear();
  if (file >= 0 && function >= 0) {
    const auto &parameters = workspace_.files.at(static_cast<std::size_t>(file)).functions
                                 .at(static_cast<std::size_t>(function)).parameters;
    for (const auto &parameter : parameters) {
      parameterBox_->addItem(parameter.name);
    }
  }
  parameterBox_->setCurrentIndex(parameterBox_->count() > 0 ? 0 : -1);
  invalidateTrace();
}

void Window::invalidateTrace() {
  traceModel_->show(std::nullopt);
  treeCount_->clear();
  clearInspector();
  if (workspace_.root.isEmpty()) {
    showTreeMessage(QStringLiteral("Open a source folder"),
                    QStringLiteral("Choose a file, function and parameter to follow its call arguments."),
                    true);
  } else if (workspace_.files.empty()) {
    showTreeMessage(QStringLiteral("No supported source files"),
                    QStringLiteral("Open a folder with source files to explore a call tree."), true);
  } else if (parameterBox_->currentIndex() < 0) {
    showTreeMessage(QStringLiteral("No parameters available"),
                    QStringLiteral("Choose a file and function with a named parameter."));
  } else {
    showTreeMessage(QStringLiteral("Ready to trace"),
                    QStringLiteral("Run the trace to see where the selected parameter is passed."));
  }
  if (!busy_ && !workspace_.root.isEmpty()) {
    const bool warned = !workspace_.warnings.isEmpty();
    setStatus(warned ? QStringLiteral("Index ready with warnings") : QStringLiteral("Index ready"), warned);
  }
  updateActions();
}

void Window::runTrace() {
  if (!runButton_->isEnabled()) {
    return;
  }
  const auto &file = workspace_.files.at(static_cast<std::size_t>(fileBox_->currentIndex()));
  const auto &function = file.functions.at(static_cast<std::size_t>(functionBox_->currentIndex()));
  const auto parameter = function.parameters.at(static_cast<std::size_t>(parameterBox_->currentIndex()));
  invalidateTrace();
  setBusy(true);
  showTreeMessage(QStringLiteral("Tracing %1").arg(parameter.name),
                  QStringLiteral("Following call arguments through the source index."));
  setStatus(QStringLiteral("Running parameter trace…"));
  QMetaObject::invokeMethod(worker_, [this, parameter] {
    try {
      auto result = backend_->trace(parameter);
      QMetaObject::invokeMethod(this, [this, result = std::move(result)]() mutable {
        setBusy(false);
        showTrace(std::move(result));
      }, Qt::QueuedConnection);
    } catch (const std::exception &error) {
      const auto message = QString::fromUtf8(error.what());
      QMetaObject::invokeMethod(this, [this, message] {
        setBusy(false);
        showTreeMessage(QStringLiteral("Trace failed"), message);
        setStatus(message, true);
      }, Qt::QueuedConnection);
    }
  }, Qt::QueuedConnection);
}

void Window::showTrace(TraceResult result) {
  traceModel_->show(std::move(result));
  const auto root = traceModel_->index(0, 0);
  const auto count = traceModel_->hops();
  treeCount_->setText(count == 1 ? QStringLiteral("1 hop") : QStringLiteral("%1 hops").arg(count));
  treeStack_->setCurrentWidget(tree_);
  if (count < 300) {
    tree_->expandAll();
  } else {
    tree_->expandToDepth(2);
  }
  tree_->setCurrentIndex(root);
  tree_->setFocus(Qt::OtherFocusReason);
  updateActions();
  if (count == 0) {
    setStatus(QStringLiteral("No matching call arguments"));
  } else {
    setStatus(QStringLiteral("Trace complete"));
  }
}

void Window::inspectNode(const QModelIndex &index) {
  if (!index.isValid()) {
    clearInspector();
    return;
  }
  const auto node = traceModel_->traceNode(index);
  inspectTitle_->setText(node.name);
  inspectKind_->setText(displayStatus(node.status));
  QString details;
  const auto addDetail = [&details](const QString &name, const QString &value) {
    if (!value.isEmpty()) {
      details += QStringLiteral("<tr><td width='82' valign='top' style='color:%1'>%2</td>"
                                "<td valign='top' style='color:%3'>%4</td></tr>")
                     .arg(muted.name(), name, chalk.name(), value.toHtmlEscaped());
    }
  };
  if (index.parent().isValid()) {
    addDetail(QStringLiteral("Call site"), displayLocation(node.location));
    addDetail(QStringLiteral("Callee"), node.callee);
    if (!node.argument.isEmpty()) {
      addDetail(QStringLiteral("Argument %1").arg(node.argumentPosition), node.argument);
    }
    addDetail(QStringLiteral("Via"), node.via);
    addDetail(QStringLiteral("Target"), displayLocation(node.target));
    addDetail(QStringLiteral("Path"), node.breadcrumbs);
    for (const auto &rule : node.ruleLabels) {
      addDetail(QStringLiteral("Rule"), rule);
    }
  } else {
    addDetail(QStringLiteral("Parameter"), displayLocation(node.location));
  }
  inspectDetails_->setHtml(QStringLiteral("<table cellspacing='3' width='100%'>%1</table>").arg(details));
  showSource(node.location);
}

void Window::clearInspector() {
  inspectTitle_->setText(QStringLiteral("No node selected"));
  inspectKind_->clear();
  inspectDetails_->clear();
  sourceLocation_->clear();
  sourceLocation_->setToolTip({});
  sourceView_->showMessage(QStringLiteral("Select a trace node to preview the source."));
}

void Window::showSource(const Location &location) {
  showSource(*sourceView_, *sourceLocation_, location);
}

void Window::showSource(SourceView &view, QLabel &label, const Location &location) {
  const auto display = displayLocation(location);
  label.setText(display.isEmpty() ? QStringLiteral("Source preview") : display);
  label.setToolTip(display);
  const auto indexed = std::find_if(workspace_.files.begin(), workspace_.files.end(),
                                    [&location](const File &file) { return file.path == location.path; });
  if (workspace_.root.isEmpty() || indexed == workspace_.files.end()) {
    view.showMessage(QStringLiteral("Source is unavailable for this node."));
    return;
  }
  const auto absolute = QDir(workspace_.root).absoluteFilePath(location.path);
  const QFileInfo info(absolute);
  if (QDir::isAbsolutePath(location.path) || info.canonicalFilePath() != absolute || !info.isFile()) {
    view.showMessage(QStringLiteral("The indexed file is unavailable."));
    return;
  }
  view.load(absolute, location, *indexed, info.size() > maxPreviewBytes);
}

void Window::copySelection() const {
  const auto item = tree_->currentIndex().siblingAtColumn(0);
  if (!item.isValid()) return;
  auto text = item.data(Qt::ToolTipRole).toString();
  if (text.isEmpty()) text = item.data().toString();
  for (int column = 1; column < traceModel_->columnCount(); ++column) {
    const auto value = item.siblingAtColumn(column).data().toString();
    if (!value.isEmpty()) text += QStringLiteral("\n%1").arg(value);
  }
  QApplication::clipboard()->setText(text);
}

void Window::setBusy(bool busy) {
  busy_ = busy;
  updateActions();
  setCursor(busy ? Qt::BusyCursor : Qt::ArrowCursor);
}

void Window::updateActions() {
  const bool ready = !busy_ && parameterBox_->currentIndex() >= 0;
  const bool canExpand = traceModel_->hops() > 0;
  expandButton_->setText(traceModel_->hops() < maxExpandAllHops ? QStringLiteral("Expand all")
                                                   : QStringLiteral("Expand next branch"));
  openButton_->setEnabled(!busy_);
  reloadButton_->setEnabled(!busy_ && !workspace_.root.isEmpty());
  cancelIndexButton_->setVisible(bool(indexCancellation_));
  cancelIndexButton_->setEnabled(indexCancellation_ && !indexCancellation_->cancelled());
  treeMessageButton_->setEnabled(!busy_);
  openShortcut_->setEnabled(!busy_);
  fileBox_->setEnabled(!busy_ && fileBox_->count() > 0);
  functionBox_->setEnabled(!busy_ && functionBox_->count() > 0);
  parameterBox_->setEnabled(ready);
  runButton_->setEnabled(ready);
  traceShortcut_->setEnabled(ready && workspaceTabs_->currentIndex() == 0);
  expandButton_->setEnabled(canExpand);
  collapseButton_->setEnabled(canExpand);
}

void Window::setStatus(const QString &message, bool warning) {
  statusMessage_->setText(message);
  statusMessage_->setToolTip(message);
  auto palette = statusDot_->palette();
  palette.setColor(QPalette::WindowText, warning || busy_ ? mist : ash);
  statusDot_->setPalette(palette);
}

void Window::showTreeMessage(const QString &title, const QString &message, bool offerFolder) {
  treeMessageTitle_->setText(title);
  treeMessageBody_->setText(message);
  treeMessageButton_->setVisible(offerFolder);
  treeStack_->setCurrentWidget(treeMessage_);
}

QSpinBox *makeStepper() { return new StepSpinBox; }

void applyAppearance() {
  const QDir fonts(QStringLiteral(":/fonts"));
  for (const auto &filename : fonts.entryList({QStringLiteral("*.ttf")}, QDir::Files)) {
    QFontDatabase::addApplicationFont(fonts.filePath(filename));
  }
  QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
  QApplication::setFont(brandFont(QStringLiteral("IBM Plex Sans"), 13));
  auto palette = QApplication::palette();
  palette.setColor(QPalette::Window, basalt);
  palette.setColor(QPalette::WindowText, chalk);
  palette.setColor(QPalette::Base, inset);
  palette.setColor(QPalette::AlternateBase, slate);
  palette.setColor(QPalette::Text, chalk);
  palette.setColor(QPalette::Button, slate);
  palette.setColor(QPalette::ButtonText, chalk);
  palette.setColor(QPalette::Highlight, edge);
  palette.setColor(QPalette::HighlightedText, chalk);
  palette.setColor(QPalette::PlaceholderText, muted);
  palette.setColor(QPalette::ToolTipBase, slate);
  palette.setColor(QPalette::ToolTipText, chalk);
  palette.setColor(QPalette::Disabled, QPalette::Text, ash);
  palette.setColor(QPalette::Disabled, QPalette::ButtonText, ash);
  QApplication::setPalette(palette);
  QApplication::setWindowIcon(appIcon());

  auto sheet = QStringLiteral(R"qss(
    QWidget#application, QFrame#masthead { background: @basalt; }
    QTabWidget#workspaceTabs::pane { border: 0; border-top: 1px solid @slate; }
    QTabWidget#workspaceTabs QTabBar::tab {
      background: @basalt; color: @muted; padding: 9px 16px; border-bottom: 2px solid @basalt;
    }
    QTabWidget#workspaceTabs QTabBar::tab:selected {
      background: @inset; color: @chalk; border-bottom-color: @mist;
    }
    QLabel#querySourceLocation { color: @mist; background: @slate; padding: 8px 10px; }
    QTreeView#repositoryTree { background: @inset; border: 1px solid @slate; outline: 0; }
    QTreeView#repositoryTree::item { padding: 4px 0; }
    QTreeView#repositoryTree::item:selected { color: @chalk; background: @edge; }
    QFrame#callGraphRoot { background: @slate; border: 1px solid @ochre; border-radius: 5px; }
    QFrame#callGraphSite { background: @inset; border: 1px solid @edge; border-radius: 5px; }
    QLabel#callGraphStatus, QLabel#repositoryCoverage { color: @muted; }
    QLabel#repositoryLocation { color: @mist; padding: 6px; }
    QWidget#queryPreviewPanel { background: @inset; }
    QTreeWidget#queryHistory, QTableView#queryResults, QPlainTextEdit#queryEditor,
    QPlainTextEdit#queryNotice, QTreeView#queryTree { border: 1px solid @slate; background: @inset; }
    QPushButton#runQuery {
      background: @ochre; color: @basalt; border-color: @ochre; font-weight: 600;
    }
    QPushButton#runQuery:hover { background: @ochreHover; border-color: @ochreHover; }
    QPushButton#runQuery:focus { border-color: @chalk; }
    QPushButton#runQuery:disabled { background: @slate; color: @ash; border-color: @edge; }
    QLabel#queryPanelTitle { color: @chalk; font-weight: 600; font-size: 15px; }
    QLabel#queryMetadata { color: @muted; }

    QFrame#masthead { border-bottom: 1px solid @slate; }
    QLabel#brandTitle { color: @chalk; }
    QFrame#brandRule { background: @edge; }
    QLabel#productTitle, QLabel#workspaceLabel { color: @muted; }
    QLabel#workspaceLabel { margin-right: 4px; }
    QFrame#traceControls, QFrame#treePanel, QFrame#inspectorPanel {
      background: @inset; border: 1px solid @slate; border-radius: 5px;
    }
    QLabel#controlLabel { color: @muted; }
    QComboBox, QSpinBox, QPushButton {
      min-height: 31px; color: @chalk; padding: 0 10px;
      background: @basalt; border: 1px solid @edge; border-radius: 3px;
    }
    QComboBox:hover, QSpinBox:hover, QPushButton:hover { border-color: @ash; background: @slate; }
    QComboBox:focus, QSpinBox:focus, QPushButton:focus { border-color: @mist; }
    QComboBox:disabled, QSpinBox:disabled, QPushButton:disabled {
      color: @ash; background: @inset; border-color: @slate;
    }
    QSpinBox::up-button, QSpinBox::down-button {
      background: @slate; border-left: 1px solid @edge; width: 16px;
    }
    QSpinBox::up-button:hover, QSpinBox::down-button:hover { background: @edge; }
    QComboBox QAbstractItemView {
      border: 1px solid @edge; background: @slate; color: @chalk; selection-background-color: @edge;
    }
    QPushButton#runTrace {
      background: @ochre; color: @basalt; border-color: @ochre; font-weight: 600;
    }
    QPushButton#runTrace:hover { background: @ochreHover; border-color: @ochreHover; }
    QPushButton#runTrace:pressed { background: @ochrePressed; }
    QPushButton#runTrace:focus { border-color: @chalk; }
    QPushButton#runTrace:disabled { background: @slate; color: @ash; border-color: @edge; }
    QPushButton#expandTree, QPushButton#collapseTree, QPushButton#indexWarnings {
      min-height: 24px; color: @muted; padding: 0 7px; background: transparent; border-color: transparent;
    }
    QPushButton#expandTree:hover, QPushButton#collapseTree:hover, QPushButton#indexWarnings:hover {
      background: @inset; border-color: @edge;
    }
    QPushButton#expandTree:focus, QPushButton#collapseTree:focus, QPushButton#indexWarnings:focus {
      border-color: @mist;
    }
    QPushButton#expandTree:disabled, QPushButton#collapseTree:disabled { color: @ash; }
    QFrame#panelHeader {
      background: @slate; border-bottom: 1px solid @edge;
      border-top-left-radius: 4px; border-top-right-radius: 4px;
    }
    QLabel#panelTitle, QLabel#emptyTitle { color: @chalk; }
    QLabel#panelMeta { color: @muted; margin-left: 3px; }
    QLabel#emptyBody { color: @muted; margin-bottom: 6px; }
    QTreeView#callTree { background: @inset; border: 0; outline: 0; }
    QTreeView::item:selected { background: @edge; color: @chalk; }
    QTreeView::item:hover { background: @slate; }
    QHeaderView { background: @inset; }
    QHeaderView::section {
      background: @basalt; color: @muted; border: 0; border-bottom: 1px solid @edge; padding: 8px 10px;
    }
    QLabel#inspectTitle { color: @chalk; padding: 12px 13px 5px; }
    QTextBrowser#inspectDetails { border: 0; padding: 0 10px 3px; background: @inset; }
    QWidget#sourceHeader { background: @slate; border-top: 1px solid @edge; border-bottom: 1px solid @edge; }
    QLabel#sourceTitle { color: @mist; }
    QLabel#sourceLocation { color: @muted; }
    QPlainTextEdit#sourcePreview, QPlainTextEdit#querySourcePreview { background: @basalt; padding: 6px; border: 0; selection-background-color: @edge; }
    QSplitter::handle:hover { background: @edge; }
    QFrame#statusBar { background: @basalt; border-top: 1px solid @slate; }
    QLabel#statusMessage { color: @muted; font-size: 12px; }
    QLabel#statusFiles { color: @muted; }
    QLabel#statusDot { font-size: 9px; }
  )qss");
  const std::pair<QString, QColor> colors[] = {
      {QStringLiteral("@basalt"), basalt}, {QStringLiteral("@slate"), slate},
      {QStringLiteral("@inset"), inset}, {QStringLiteral("@edge"), edge},
      {QStringLiteral("@chalk"), chalk}, {QStringLiteral("@mist"), mist},
      {QStringLiteral("@ash"), ash}, {QStringLiteral("@muted"), muted},
      {QStringLiteral("@ochreHover"), ochreHover}, {QStringLiteral("@ochrePressed"), ochrePressed},
      {QStringLiteral("@ochre"), ochre}};
  for (const auto &[token, color] : colors) {
    sheet.replace(token, color.name());
  }
  qApp->setStyleSheet(sheet);
}

} // namespace sq::gui

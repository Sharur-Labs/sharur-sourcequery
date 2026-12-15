#include "query_workspace.hpp"
#include "../native/completion.hpp"
#include <QAction>
#include <QMenu>
#include <QPlainTextEdit>
#include <QShortcut>
#include <QTableView>
#include <QToolTip>

namespace sq::gui {
namespace {
QString literal(QString value) {
  return u'\'' + value.replace(u'\'', QStringLiteral("''")) + u'\'';
}
QString label(QString text) { return text.replace(u'&', QStringLiteral("&&")); }
} // namespace

void QueryWorkspace::installEditorTools() {
  editor_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  editor_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
  auto *complete = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Space), editor_);
  complete->setContext(Qt::WidgetShortcut);
  connect(complete, &QShortcut::activated, this, &QueryWorkspace::suggest);
  auto *explore = new QMenu(QStringLiteral("Explore function"), table_);
  explore->setObjectName(QStringLiteral("exploreFunction"));
  table_->addAction(explore->menuAction());
  connect(explore, &QMenu::aboutToShow, this, [this, explore] {
    explore->clear();
    const auto selected = table_->currentIndex();
    if (!selected.isValid() || displayedGeneration_ != generation_) {
      explore->addAction(QStringLiteral("Select a current result first"))->setEnabled(false);
      return;
    }
    // Use the typed values because the table may shorten long paths.
    const auto value = [&](const QString &name) -> QString {
      const auto *model = selected.model();
      for (int i = 0; i < model->columnCount(); ++i) {
        if (model->headerData(i, Qt::Horizontal).toString() == name)
          return selected.siblingAtColumn(i).data(Qt::UserRole + 2).toString();
      }
      return {};
    };
    const auto function = value(QStringLiteral("function_name"));
    if (function.isEmpty()) {
      explore->addAction(QStringLiteral("Choose a row with a function name"))->setEnabled(false);
      return;
    }
    const auto file = value(QStringLiteral("path"));
    const auto scope = file.isEmpty() ? QString{} : QStringLiteral(" FILE ") + literal(file);
    auto draft = [this, explore, generation = generation_](const QString &title, const QString &query) {
      auto *action = explore->addAction(label(title));
      connect(action, &QAction::triggered, this, [this, generation, query] {
        if (generation != generation_) return;
        editor_->setPlainText(query + u';');
        editor_->setFocus();
      });
    };
    draft(QStringLiteral("Calls to ") + function, QStringLiteral("CALLS TO ") + literal(function));
    draft(QStringLiteral("Calls from ") + function, QStringLiteral("CALLS FROM ") + literal(function) + scope);
    const auto signature = value(QStringLiteral("parameters"));
    QStringList parameters;
    if (signature.startsWith(u'(') && signature.endsWith(u')')) {
      parameters = signature.mid(1, signature.size() - 2).split(QStringLiteral(", "), Qt::SkipEmptyParts);
    } else if (const auto parameter = value(QStringLiteral("parameter")); !parameter.isEmpty()) {
      parameters << parameter;
    }
    if (!parameters.isEmpty()) explore->addSeparator();
    for (const auto &parameter : parameters) {
      draft(QStringLiteral("Trace ") + parameter, QStringLiteral("TRACE PARAMETER ") +
            literal(parameter) + QStringLiteral(" IN ") + literal(function) + scope + QStringLiteral(" DEPTH 3"));
      draft(QStringLiteral("Locate uses of ") + parameter, QStringLiteral("LOCATE ") + literal(parameter));
    }
  });
}

void QueryWorkspace::suggest() {
  if (completionPending_ || editor_->textCursor().hasSelection()) return;
  const auto text = editor_->document()->toRawText().replace(QChar::ParagraphSeparator, u'\n');
  const auto cursor = editor_->textCursor().position();
  const auto offset = text.left(cursor).toUtf8().size();
  const auto revision = editor_->document()->revision();
  const auto generation = generation_;
  completionPending_ = true;
  workers_.start([this, snapshot = snapshot_, values = bindings_, generation, revision, cursor, offset, text] {
    CompletionResult options{};
    const auto input = text.toStdString();
    try {
      auto reader = snapshot ? snapshot->reader() : nullptr;
      options = sq::complete(input, static_cast<std::size_t>(offset), reader.get(), values);
    } catch (const std::exception &) {
      // The editor remains usable if a snapshot reader cannot be created.
    }
    const auto begin = QString::fromUtf8(input.data(), static_cast<qsizetype>(options.replace_begin)).size();
    const auto end = QString::fromUtf8(input.data(), static_cast<qsizetype>(options.replace_end)).size();
    QMetaObject::invokeMethod(this, [this, generation, revision, cursor, begin, end,
                                    options = std::move(options)] {
      completionPending_ = false;
      const auto current = [this, generation, revision, cursor] {
        return generation == generation_ && revision == editor_->document()->revision() &&
               cursor == editor_->textCursor().position() && !editor_->textCursor().hasSelection();
      };
      if (!current() || !editor_->hasFocus()) return;
      const auto position = editor_->viewport()->mapToGlobal(editor_->cursorRect().bottomLeft());
      const auto insert = [this, current, begin, end](const QString &replacement) {
        if (!current()) return;
        auto edit = editor_->textCursor();
        edit.setPosition(static_cast<int>(begin));
        edit.setPosition(static_cast<int>(end), QTextCursor::KeepAnchor);
        edit.insertText(replacement);
        editor_->setTextCursor(edit);
      };
      if (options.suggestions.empty()) {
        QToolTip::showText(position, QStringLiteral("No suggestions"), editor_);
      } else if (options.suggestions.size() == 1 && !options.incomplete) {
        insert(QString::fromStdString(options.suggestions.front().replacement));
      } else {
        auto *popup = new QMenu(editor_);
        popup->setObjectName(QStringLiteral("queryCompletions"));
        popup->setAttribute(Qt::WA_DeleteOnClose);
        for (const auto &choice : options.suggestions) {
          auto *item = popup->addAction(label(QString::fromStdString(choice.display)));
          connect(item, &QAction::triggered, this, [insert, replacement = choice.replacement] {
            insert(QString::fromStdString(replacement));
          });
        }
        popup->popup(position, popup->actions().first());
      }
    }, Qt::QueuedConnection);
  });
}
} // namespace sq::gui

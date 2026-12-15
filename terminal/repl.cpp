#include "native/cli.hpp"
#include "native/line_editor.hpp"

#include <cstdio>
#include <iostream>

#ifdef _WIN32
#include <io.h>
#else
#include <histedit.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <clocale>
#include <cstdlib>
#include <cwchar>
#include <memory>
#endif

namespace sq {
#ifndef _WIN32
namespace {
class TerminalEditor final : public LineEditor {
public:
  Status read(const char *prompt, std::string &line, const LineCompleter &complete) override {
    if (!initialized_) {
      initialize();
    }
    if (!edit_) {
      std::cout << prompt << std::flush;
      if (std::getline(std::cin, line)) {
        return Status::line;
      }
      return std::cin.bad() ? Status::error : Status::eof;
    }

    const std::string_view label(prompt);
    prompt_.assign(label.begin(), label.end());
    completer_ = &complete;
    // Enter editing mode before the prompt becomes visible. In cooked mode
    // early control keys, such as Ctrl+D, can be consumed by the terminal.
    el_set(edit_.get(), EL_PREP_TERM, 1);
    int size = 0;
    errno = 0;
    const char *text = el_gets(edit_.get(), &size);
    completer_ = nullptr;
    if (!text || size <= 0) {
      return size < 0 && errno != 0 ? Status::error : Status::eof;
    }
    line.assign(text, static_cast<std::size_t>(size));
    if (line.back() == '\n') {
      line.pop_back();
    }
    return Status::line;
  }

  void remember(const std::string &line) override {
    if (edit_) {
      HistEvent event{};
      history(history_.get(), &event, H_ENTER, line.c_str());
    }
  }

private:
  void initialize() {
    initialized_ = true;
    const char *term = std::getenv("TERM");
    if (!term || *term == '\0' || std::string_view(term) == "dumb") {
      return;
    }
    std::setlocale(LC_CTYPE, "");
    history_.reset(history_init());
    edit_.reset(el_init("sourcequery", stdin, stdout, stderr));
    HistEvent event{};
    if (!history_ || !edit_ || history(history_.get(), &event, H_SETSIZE, 500) == -1 ||
        history(history_.get(), &event, H_SETUNIQUE, 1) == -1 ||
        el_set(edit_.get(), EL_HIST, history, static_cast<void *>(history_.get())) == -1 ||
        el_set(edit_.get(), EL_EDITOR, "emacs") == -1 ||
        el_set(edit_.get(), EL_SIGNAL, 1) == -1 ||
        el_set(edit_.get(), EL_CLIENTDATA, static_cast<void *>(this)) == -1 ||
        el_wset(edit_.get(), EL_PROMPT, terminal_prompt) == -1 ||
        el_set(edit_.get(), EL_ADDFN, "sourcequery-complete", "Complete the current token",
               terminal_complete) == -1 ||
        el_set(edit_.get(), EL_BIND, "^I", "sourcequery-complete",
               static_cast<const char *>(nullptr)) == -1) {
      edit_.reset();
      history_.reset();
    }
  }

  static TerminalEditor &instance(EditLine *edit) {
    void *data = nullptr;
    el_get(edit, EL_CLIENTDATA, &data);
    return *static_cast<TerminalEditor *>(data);
  }

  static wchar_t *terminal_prompt(EditLine *edit) {
    return instance(edit).prompt_.data();
  }

  static unsigned char terminal_complete(EditLine *edit, wint_t) {
    auto &editor = instance(edit);
    if (!editor.completer_ || !*editor.completer_) {
      return CC_NORM;
    }
    try {
      return editor.complete(edit);
    } catch (...) {
      // libedit must finish restoring the terminal even if a completion provider fails.
      return CC_ERROR;
    }
  }

  unsigned char complete(EditLine *edit) const {
    const auto *info = el_line(edit);
    if (!info->buffer) {
      return CC_ERROR;
    }
    const std::string_view line(info->buffer, info->lastchar - info->buffer);
    const auto cursor = static_cast<std::size_t>(info->cursor - info->buffer);
    const auto result = (*completer_)(line, cursor);
    if (result.suggestions.empty() || result.replace_begin > cursor ||
        cursor > result.replace_end || result.replace_end > line.size()) {
      return CC_ERROR;
    }
    std::string_view prefix = result.suggestions.front().replacement;
    for (const auto &suggestion : result.suggestions) {
      prefix = prefix.substr(0, std::mismatch(prefix.begin(), prefix.end(),
                                             suggestion.replacement.begin(),
                                             suggestion.replacement.end()).first - prefix.begin());
    }
    // A shared prefix may end in the middle of a character.
    while (!prefix.empty() && !detail::valid_utf8(prefix)) {
      prefix.remove_suffix(1);
    }
    if (result.incomplete ||
        (result.suggestions.size() > 1 && prefix.size() <= cursor - result.replace_begin)) {
      show_choices(edit, result);
      return CC_NORM;
    }

    std::string replacement(line.substr(0, result.replace_begin));
    replacement += prefix;
    const auto new_cursor = std::mbstowcs(nullptr, replacement.c_str(), 0);
    replacement += line.substr(result.replace_end);
    if (new_cursor > INT_MAX || el_replacestr(edit, replacement.c_str()) == -1) {
      return CC_ERROR;
    }
    el_cursor(edit, static_cast<int>(new_cursor) - el_cursor(edit, 0));
    return CC_REFRESH;
  }

  static void show_choices(EditLine *edit, const LineCompletion &result) {
    std::fputs("\n", stdout);
    for (const auto &choice : result.suggestions) {
      const auto text = detail::display_text(choice.display);
      std::fprintf(stdout, "%s\n", text.c_str());
    }
    if (result.incomplete) {
      std::fputs("More matches are available.\n", stdout);
    }
    el_set(edit, EL_REFRESH);
  }

  bool initialized_ = false;
  std::wstring prompt_;
  const LineCompleter *completer_ = nullptr;
  // EditLine uses the history object until el_end returns.
  std::unique_ptr<History, decltype(&history_end)> history_{nullptr, history_end};
  std::unique_ptr<EditLine, decltype(&el_end)> edit_{nullptr, el_end};
};
} // namespace
#endif

int run(int argc, char **argv) {
#ifdef _WIN32
  const bool interactive = _isatty(_fileno(stdin)) != 0 && _isatty(_fileno(stdout)) != 0;
  return run(argc, argv, std::cin, std::cout, std::cerr, interactive);
#else
  const bool interactive = isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
  TerminalEditor editor;
  return run(argc, argv, std::cin, std::cout, std::cerr, interactive,
             interactive ? &editor : nullptr);
#endif
}
} // namespace sq

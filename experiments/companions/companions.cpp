#include "cli.hpp"
#include "sql.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;
constexpr std::size_t max_git_output = std::size_t{4} * 1024 * 1024;
constexpr int default_commits = 200;
constexpr int max_commits = 500;
constexpr int default_focus_files = 5;
constexpr int max_focus_files = 20;
// Git lists these repository-local settings with rev-parse --local-env-vars.
// Clear them in the subprocess so -C selects the requested repository.
constexpr std::array repo_environment{"GIT_ALTERNATE_OBJECT_DIRECTORIES",
                                      "GIT_CONFIG",
                                      "GIT_CONFIG_PARAMETERS",
                                      "GIT_CONFIG_COUNT",
                                      "GIT_OBJECT_DIRECTORY",
                                      "GIT_DIR",
                                      "GIT_WORK_TREE",
                                      "GIT_IMPLICIT_WORK_TREE",
                                      "GIT_GRAFT_FILE",
                                      "GIT_INDEX_FILE",
                                      "GIT_NO_REPLACE_OBJECTS",
                                      "GIT_REPLACE_REF_BASE",
                                      "GIT_PREFIX",
                                      "GIT_SHALLOW_FILE",
                                      "GIT_COMMON_DIR"};
constexpr auto usage =
    "Usage: companions REPO FILE BASE TIP [MAX_COMMITS] [MAX_FOCUS_FILES]\n"
    "FILE is an exact path relative to the repository root.\n"
    "BASE is excluded and must be on TIP's first-parent chain.\n"
    "MAX_COMMITS defaults to 200 (1–500); MAX_FOCUS_FILES defaults to 5 (2–20).\n";

std::string render(std::string_view text) { return sq::detail::display_text(text, 500); }

std::string git(const fs::path &root, std::vector<std::string> arguments) {
  const std::string command = arguments.front();
  arguments.insert(arguments.begin(), {"git", "--no-pager", "-C", root.string()});
  std::vector<char *> argv;
  for (auto &argument : arguments) {
    argv.push_back(argument.data());
  }
  argv.push_back(nullptr);

  std::array<int, 2> pipe_ends{};
  if (pipe(pipe_ends.data()) == -1) {
    throw std::runtime_error("could not allocate Git output pipe");
  }
  const auto child = fork();
  if (child == -1) {
    close(pipe_ends[0]);
    close(pipe_ends[1]);
    throw std::runtime_error("could not start Git");
  }
  if (child == 0) {
    close(pipe_ends[0]);
    for (const char *name : repo_environment) {
      if (unsetenv(name) != 0) {
        _exit(126);
      }
    }
    const auto errors = open("/dev/null", O_WRONLY);
    if (errors == -1 || dup2(errors, STDERR_FILENO) == -1 ||
        dup2(pipe_ends[1], STDOUT_FILENO) == -1 || setenv("GIT_ALLOW_PROTOCOL", "", 1) != 0 ||
        setenv("GIT_NO_LAZY_FETCH", "1", 1) != 0 || setenv("GIT_OPTIONAL_LOCKS", "0", 1) != 0) {
      _exit(126);
    }
    close(errors);
    close(pipe_ends[1]);
    execvp(argv.front(), argv.data());
    _exit(127);
  }
  close(pipe_ends[1]);

  std::string output;
  std::array<char, 8192> buffer{};
  bool exceeded = false;
  ssize_t size = 0;
  do {
    size = read(pipe_ends[0], buffer.data(), buffer.size());
    if (size > 0) {
      const auto bytes = static_cast<std::size_t>(size);
      if (bytes > max_git_output - output.size()) {
        exceeded = true;
        break;
      }
      output.append(buffer.data(), bytes);
    }
  } while (size > 0 || (size == -1 && errno == EINTR));
  close(pipe_ends[0]);

  int status = 0;
  pid_t waited = -1;
  do {
    waited = waitpid(child, &status, 0);
  } while (waited == -1 && errno == EINTR);
  if (exceeded) {
    throw std::runtime_error("Git " + command + " output exceeded 4 MiB");
  }
  if (size < 0 || waited != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    throw std::runtime_error("Git " + command + " failed");
  }
  return output;
}

std::vector<std::string> records(std::string_view text, char terminator) {
  std::vector<std::string> result;
  while (!text.empty()) {
    const auto end = text.find(terminator);
    if (end == std::string_view::npos) {
      throw std::runtime_error("incomplete Git record");
    }
    result.emplace_back(text.substr(0, end));
    text.remove_prefix(end + 1);
  }
  return result;
}

std::string git_line(const fs::path &root, std::vector<std::string> arguments) {
  auto output = git(root, std::move(arguments));
  if (output.empty() || output.back() != '\n') {
    throw std::runtime_error("expected a line of Git output");
  }
  output.pop_back();
  return output;
}

std::string commit_id(const fs::path &root, std::string_view revision) {
  try {
    return git_line(
        root, {"rev-parse", "--verify", "--end-of-options", std::string(revision) + "^{commit}"});
  } catch (const std::runtime_error &error) {
    throw std::runtime_error("cannot resolve commit " + render(revision) + ": " + error.what());
  }
}

int positive_integer(std::string_view input, int lower, int upper) {
  int value = 0;
  const auto parsed = std::from_chars(input.data(), input.data() + input.size(), value);
  if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size() || value < lower ||
      value > upper) {
    throw std::invalid_argument("expected an integer from " + std::to_string(lower) + " to " +
                                std::to_string(upper));
  }
  return value;
}

struct History {
  std::map<std::string, std::vector<std::string>> coedits;
  std::vector<std::pair<std::string, std::size_t>> excluded;
  std::size_t commits = 0;
};

History analyze_history(const fs::path &root, const std::string &selected, const std::string &base,
                        const std::string &tip, int limit, int focus_files) {
  const auto commits =
      records(git(root, {"rev-list", "--first-parent", "--max-count=" + std::to_string(limit + 1),
                         base + ".." + tip}),
              '\n');
  if (commits.size() > static_cast<std::size_t>(limit)) {
    throw std::runtime_error("commit range exceeds the scan limit; choose a narrower range");
  }
  if ((commits.empty() && base != tip) ||
      (!commits.empty() && commit_id(root, commits.back() + "^1") != base)) {
    throw std::runtime_error("BASE must be on TIP's first-parent chain");
  }

  History history;
  history.commits = commits.size();
  for (const auto &commit : commits) {
    const auto paths =
        records(git(root, {"diff-tree", "-r", "--no-commit-id", "--name-only", "-z", "--no-renames",
                           "--no-ext-diff", "--no-textconv", commit + "^1", commit, "--"}),
                '\0');
    if (std::find(paths.begin(), paths.end(), selected) == paths.end()) {
      continue;
    }
    if (paths.size() > static_cast<std::size_t>(focus_files)) {
      history.excluded.emplace_back(commit, paths.size());
      continue;
    }
    for (const auto &path : paths) {
      if (path != selected) {
        history.coedits[path].push_back(commit);
      }
    }
  }
  return history;
}

struct Site {
  std::string direction;
  std::string caller_path;
  std::int64_t line;
  std::int64_t column;
  std::string callee;
  std::string target_path;
  std::int64_t target_line;
  std::string target_function;
};
using Neighbors = std::map<std::string, std::vector<Site>>;

Neighbors current_neighbors(const std::vector<sq::SourceFile> &files, const std::string &selected) {
  sq::QueryEngine engine(files);
  const sq::Bindings bindings{{"selected", selected}};
  if (engine.query("SELECT id FROM files WHERE path = :selected", bindings).rows.empty()) {
    throw std::runtime_error("selected path is absent from the current source index");
  }
  const auto resolved = engine.query(R"sql(
    WITH neighbors AS (
      SELECT DISTINCT
        CASE WHEN caller_file.path = :selected THEN target_file.path ELSE caller_file.path END AS neighbor,
        CASE WHEN caller_file.path = :selected THEN 'outgoing' ELSE 'incoming' END AS direction,
        caller_file.path AS caller_path, calls.line AS call_line, calls.column AS call_column,
        calls.callee, target_file.path AS target_path, target.line AS target_line,
        target.name AS target_function
      FROM argument_links AS link
      JOIN arguments ON arguments.id = link.argument_id
      JOIN calls ON calls.id = arguments.call_id
      JOIN functions AS caller ON caller.id = calls.function_id
      JOIN files AS caller_file ON caller_file.id = caller.file_id
      JOIN parameters ON parameters.id = link.target_parameter_id
      JOIN functions AS target ON target.id = parameters.function_id
      JOIN files AS target_file ON target_file.id = target.file_id
      WHERE link.status = 'resolved'
        AND caller_file.path <> target_file.path
        AND (caller_file.path = :selected OR target_file.path = :selected)
    )
    SELECT * FROM neighbors
    ORDER BY neighbor, caller_path, call_line, call_column, callee, target_path, target_line
  )sql",
                                     bindings);
  if (resolved.truncated) {
    throw std::runtime_error(
        "current neighbor query reached the result limit; no report generated");
  }
  Neighbors neighbors;
  for (const auto &row : resolved.rows) {
    const auto text = [&](std::size_t column) { return std::get<std::string>(row.at(column)); };
    const auto number = [&](std::size_t column) { return std::get<std::int64_t>(row.at(column)); };
    neighbors[text(0)].push_back(
        {text(1), text(2), number(3), number(4), text(5), text(6), number(7), text(8)});
  }
  return neighbors;
}

void print_sites(const std::vector<Site> &sites) {
  for (const auto &site : sites) {
    std::cout << "    " << site.direction << ' ' << render(site.caller_path) << ':' << site.line
              << ':' << site.column << " " << render(site.callee) << " -> "
              << render(site.target_path) << ':' << site.target_line << " "
              << render(site.target_function) << '\n';
  }
}

void print_coedits(const std::string &path, const std::vector<std::string> &commits) {
  std::cout << "  " << render(path) << " (" << commits.size() << " focused commits)\n";
  for (const auto &commit : commits) {
    std::cout << "    commit " << commit << '\n';
  }
}

void print_report(const std::string &selected, const std::string &base, const std::string &tip,
                  int focus_files, const History &history, const Neighbors &neighbors) {
  std::cout << "Selected file: " << render(selected) << "\nHistory: " << base << ".." << tip
            << "\nInspected first-parent commits: " << history.commits
            << "\nFocus threshold: at most " << focus_files << " paths per commit"
            << "\nExcluded broad commits touching the selected file: " << history.excluded.size()
            << '\n';
  for (const auto &[commit, paths] : history.excluded) {
    std::cout << "  " << commit << " (" << paths << " paths)\n";
  }
  std::cout << "\nRepeated focused co-edits and current call evidence\n";
  bool found = false;
  for (const auto &[path, commits] : history.coedits) {
    const auto current = neighbors.find(path);
    if (commits.size() >= 2 && current != neighbors.end()) {
      print_coedits(path, commits);
      print_sites(current->second);
      found = true;
    }
  }
  if (!found) {
    std::cout << "  (none)\n";
  }
  std::cout << "\nRepeated focused co-edits without modeled direct calls\n";
  found = false;
  for (const auto &[path, commits] : history.coedits) {
    if (commits.size() >= 2 && neighbors.count(path) == 0) {
      print_coedits(path, commits);
      found = true;
    }
  }
  if (!found) {
    std::cout << "  (none)\n";
  }
  std::cout << "\nCurrent call neighbors with no focused co-edits\n";
  found = false;
  for (const auto &[path, sites] : neighbors) {
    if (history.coedits.count(path) == 0) {
      std::cout << "  " << render(path) << '\n';
      print_sites(sites);
      found = true;
    }
  }
  if (!found) {
    std::cout << "  (none)\n";
  }
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    std::cout << usage;
    return 0;
  }
  if (argc < 5 || argc > 7) {
    std::cerr << usage;
    return 2;
  }
  try {
    const int limit = argc >= 6 ? positive_integer(argv[5], 1, max_commits) : default_commits;
    const int focus =
        argc == 7 ? positive_integer(argv[6], 2, max_focus_files) : default_focus_files;
    const fs::path root(git_line(argv[1], {"rev-parse", "--show-toplevel"}));
    const std::string selected(argv[2]);
    const auto base = commit_id(root, argv[3]);
    const auto tip = commit_id(root, argv[4]);
    const auto history = analyze_history(root, selected, base, tip, limit, focus);
    const auto neighbors = current_neighbors(sq::discover(root, std::cerr), selected);
    print_report(selected, base, tip, focus, history, neighbors);
    return 0;
  } catch (const std::exception &error) {
    sq::detail::diagnostic(std::cerr, "error", error.what());
    return 1;
  }
}

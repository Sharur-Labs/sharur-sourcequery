#include "parser.hpp"
#include "extract.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

extern "C" {
const TSLanguage *tree_sitter_python();
const TSLanguage *tree_sitter_javascript();
const TSLanguage *tree_sitter_typescript();
const TSLanguage *tree_sitter_tsx();
const TSLanguage *tree_sitter_c();
const TSLanguage *tree_sitter_cpp();
const TSLanguage *tree_sitter_c_sharp();
const TSLanguage *tree_sitter_rust();
const TSLanguage *tree_sitter_go();
const TSLanguage *tree_sitter_java();
const TSLanguage *tree_sitter_ruby();
}

namespace sq {
namespace {
struct Grammar {
  std::string_view language;
  const TSLanguage *(*load)();
  void (*extract)(SourceFile &, TSNode, std::string_view);
};

constexpr Grammar grammars[]{
    {"python", tree_sitter_python, extract_script},
    {"javascript", tree_sitter_javascript, extract_script},
    {"typescript", tree_sitter_typescript, extract_script},
    {"tsx", tree_sitter_tsx, extract_script},
    {"c", tree_sitter_c, extract_compiled},
    {"cpp", tree_sitter_cpp, extract_compiled},
    {"csharp", tree_sitter_c_sharp, extract_csharp},
    {"rust", tree_sitter_rust, extract_compiled},
    {"go", tree_sitter_go, extract_compiled},
    {"java", tree_sitter_java, extract_java},
    {"ruby", tree_sitter_ruby, extract_ruby},
};

const Grammar &grammar_for(std::string_view language) {
  for (const auto &grammar : grammars) {
    if (grammar.language == language)
      return grammar;
  }
  throw std::invalid_argument("Unsupported language: " + std::string(language));
}

struct Extension {
  std::string_view suffix;
  std::string_view language;
};

constexpr Extension extensions[]{
    {"py", "python"},      {"pyw", "python"},     {"pyi", "python"},     {"js", "javascript"},
    {"jsx", "javascript"}, {"mjs", "javascript"}, {"cjs", "javascript"}, {"ts", "typescript"},
    {"mts", "typescript"}, {"cts", "typescript"}, {"tsx", "tsx"},        {"c", "c"},
    {"h", "cpp"},          {"cc", "cpp"},         {"cp", "cpp"},         {"cpp", "cpp"},
    {"cxx", "cpp"},        {"c++", "cpp"},        {"hh", "cpp"},         {"hpp", "cpp"},
    {"hxx", "cpp"},        {"h++", "cpp"},        {"ipp", "cpp"},        {"tpp", "cpp"},
    {"rs", "rust"},        {"go", "go"},         {"java", "java"},     {"cs", "csharp"},
    {"rb", "ruby"},
};

constexpr auto max_suffix_size = [] {
  std::size_t length = 0;
  for (const auto &extension : extensions) {
    length = std::max(length, extension.suffix.size());
  }
  return length;
}();

using Parser = std::unique_ptr<TSParser, decltype(&ts_parser_delete)>;
using Tree = std::unique_ptr<TSTree, decltype(&ts_tree_delete)>;
} // namespace

std::string language_for(std::string_view path) {
  const auto dot = path.find_last_of("./\\");
  if (dot == std::string_view::npos || path[dot] != '.' || path.size() - dot - 1 > max_suffix_size)
    return {};
  std::string suffix(path.substr(dot + 1));
  for (char &ch : suffix) {
    if (ch >= 'A' && ch <= 'Z')
      ch = static_cast<char>(ch + ('a' - 'A'));
  }
  for (const auto &item : extensions) {
    if (item.suffix == suffix)
      return std::string(item.language);
  }
  return {};
}

SourceFile parse_file(std::string path, std::string_view source, std::string language) {
  const auto &grammar = grammar_for(language);
  // Keep one-based byte columns representable in the syntax records.
  if (source.size() >= static_cast<std::size_t>(std::numeric_limits<int>::max()))
    throw std::length_error("Source file is too large: " + path);

  // Each worker reuses its parser. Trees and source text survive only until
  // extraction finishes, so the index holds no borrowed Tree-sitter nodes.
  thread_local const Parser parser(ts_parser_new(), ts_parser_delete);
  if (!parser || !ts_parser_set_language(parser.get(), grammar.load()))
    throw std::runtime_error("Cannot load Tree-sitter grammar for " + language);
  Tree tree(ts_parser_parse_string(parser.get(), nullptr, source.empty() ? "" : source.data(),
                                  static_cast<std::uint32_t>(source.size())),
            ts_tree_delete);
  if (!tree)
    throw std::runtime_error("Tree-sitter could not parse " + path);
  const TSNode root = ts_tree_root_node(tree.get());
  SourceFile file{std::move(path), std::move(language), {}, ts_node_has_error(root), {}, {}};
  grammar.extract(file, root, source);
  tree.reset();
  // The records are complete and may stay alive through the entire index build
  // and until the first lifecycle query. Release extraction's spare capacity
  // while touching just one file's records at a time.
  for (auto &function : file.functions) {
    for (auto &call : function.calls) {
      call.arguments.shrink_to_fit();
    }
    function.parameters.shrink_to_fit();
    function.calls.shrink_to_fit();
    function.assignments.shrink_to_fit();
    function.returns.shrink_to_fit();
  }
  file.functions.shrink_to_fit();
  return file;
}
} // namespace sq

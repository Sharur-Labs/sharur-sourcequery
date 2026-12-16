#pragma once

#include "model.hpp"

#include <string>
#include <string_view>
#include <tree_sitter/api.h>
#include <unordered_map>
#include <vector>

namespace sq {
// Only a template on the final, directly named callee is normalized.
std::string cpp_template_call_name(TSNode callee, std::string_view source);

struct CppUsingName {
  std::string_view scope, target;
  bool ambiguous = false;
  explicit operator bool() const { return !target.empty(); }
  std::string qualified() const;
};

class CppUsingDeclarations {
public:
  CppUsingDeclarations() = default;
  CppUsingDeclarations(TSNode root, std::string_view source);

  CppUsingName lookup(std::string_view name, ByteOffset offset) const;

private:
  struct Namespace {
    ByteOffset start, end;
    std::string name;
  };
  struct Declaration {
    std::size_t owner;
    ByteOffset visible_from;
    std::string target;
  };
  std::vector<Namespace> namespaces_;
  std::unordered_map<std::string, std::vector<Declaration>> names_;
};
} // namespace sq

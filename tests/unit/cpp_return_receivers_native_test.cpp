#include "flow.hpp"
#include "parser.hpp"

#include <gtest/gtest.h>

namespace {
sq::SourceFile parse_cpp(std::string path, std::string_view text) {
  auto file = sq::parse_file(std::move(path), text, "cpp");
  EXPECT_FALSE(file.has_errors) << file.path;
  return file;
}

TEST(NativeCppReturnReceivers, UsesTheFactorysTypeScopeAcrossFiles) {
  const std::vector files{
      parse_cpp("factory.cpp", R"(namespace factory {
struct Engine { void query(int from_factory) {} };
Engine snapshot(int mode = 0) { return {}; }
})"),
      parse_cpp("inspect.cpp", R"(namespace caller {
struct Engine { void query(int from_caller) {} };
void inspect(int input) {
  auto engine = (::factory::snapshot());
  engine . query(input);
}
})"),
  };
  ASSERT_EQ(files[1].functions.size(), 2U);
  ASSERT_EQ(files[1].functions[1].calls.size(), 2U);
  EXPECT_EQ(files[1].functions[1].calls[1].callee, "engine . query");
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 1U);
  ASSERT_NE(links[0].target, nullptr);
  EXPECT_EQ(links[0].target->name, "from_factory");
}

TEST(NativeCppReturnReceivers, UsesLeadingAndTrailingReturnTypeScopes) {
  const std::vector files{parse_cpp("factory.cpp", R"(struct Engine {
  void query(int from_global) {}
};
namespace factory {
struct Engine { void query(int from_namespace) {} };
struct Source {
  static ::Engine leading();
  static auto trailing() -> Engine;
};
}
Engine factory::Source::leading() { return {}; }
auto factory::Source::trailing() -> Engine { return {}; }
void inspect(int input) {
  auto lead = factory::Source::leading();
  auto trail = factory::Source::trailing();
  lead.query(input);
  trail.query(input);
})")};
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 2U);
  ASSERT_NE(links[0].target, nullptr);
  ASSERT_NE(links[1].target, nullptr);
  EXPECT_EQ(links[0].target->name, "from_global");
  EXPECT_EQ(links[1].target->name, "from_namespace");
}

TEST(NativeCppReturnReceivers, RequiresMatchingReceiverShape) {
  const std::vector files{parse_cpp("factory.cpp", R"(struct Engine {
  void query(int from_engine) const {}
};
Engine* pointer(void) { return nullptr; }
Engine** indirect() { return nullptr; }
auto value() -> ::Engine { return {}; }
void inspect(int input) {
  const auto& reference = value();
  auto* explicit_pointer = pointer();
  auto deduced_pointer = pointer();
  auto unsupported = indirect();
  reference.query(input);
  explicit_pointer->query(input);
  deduced_pointer->query(input);
  unsupported->query(input);
  deduced_pointer.query(input);
  reference->query(input);
})")};
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 6U);
  for (std::size_t index = 0; index < 3; ++index) {
    ASSERT_NE(links[index].target, nullptr) << index;
    EXPECT_EQ(links[index].target->name, "from_engine");
  }
  for (std::size_t index = 3; index < links.size(); ++index) {
    EXPECT_EQ(links[index].target, nullptr) << index;
  }
}

TEST(NativeCppReturnReceivers, PreservesShadowsAndAbstainsOnFactoryOverloadsAndAliases) {
  const std::vector files{parse_cpp("factory.cpp", R"(struct Engine {
  void query(int from_engine) {}
};
Engine good() { return {}; }
Engine ambiguous() { return {}; }
Engine ambiguous(int unused = 0);
using Alias = Engine;
Alias alias() { return {}; }
void inspect(int input, Engine (*callback)()) {
  auto engine = good();
  {
    auto engine = [](int) {};
    engine.query(input);
  }
  engine . query(input);
  auto good = callback;
  auto dynamic = good();
  dynamic.query(input);
  auto overload = ambiguous();
  overload.query(input);
  auto type_alias = alias();
  type_alias.query(input);
})")};
  std::vector<std::pair<std::string, std::string>> targets;
  sq::visit_links(files, {}, [&](const sq::Call &call, const sq::CallResolution &resolution) {
    if (call.callee.find("query") != std::string::npos) {
      targets.emplace_back(
          call.callee, resolution.function == nullptr ? "" : resolution.function->scope);
    }
  });
  const std::vector<std::pair<std::string, std::string>> expected{
      {"engine.query", ""},
      {"engine . query", "Engine"},
      {"dynamic.query", ""},
      {"overload.query", ""},
      {"type_alias.query", ""},
  };
  EXPECT_EQ(targets, expected);
}

TEST(NativeCppReturnReceivers, DeclinesFactoriesThatRequireAnArgument) {
  const std::vector files{parse_cpp("factory.cpp", R"(struct Wrong {
  void query(int from_wrong) {}
};
Wrong make(int mode) { return {}; }
namespace other {
struct Engine { void query(int from_other) {} };
Engine make() { return {}; }
}
using namespace other;
void inspect(int input) {
  auto engine = make();
  engine.query(input);
})")};
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 1U);
  EXPECT_EQ(links[0].target, nullptr);
}

TEST(NativeCppReturnReceivers, AbstainsOnAnAmbiguousFunctionPointerDeclaration) {
  const std::vector files{parse_cpp("factory.cpp", R"(struct Wrong {
  void query(int from_wrong) {}
};
Wrong good() { return {}; }
struct Engine { void query(int from_engine) {} };
Engine callback() { return {}; }
void inspect(int input) {
  {
    Engine (*good)() = callback;
    auto engine = good();
    engine.query(input);
  }
  auto engine = good();
  engine . query(input);
})")};
  sq::Names targets;
  sq::visit_links(files, {}, [&](const sq::Call &call, const sq::CallResolution &resolution) {
    if (call.callee == "engine.query" || call.callee == "engine . query") {
      targets.push_back(resolution.function == nullptr ? "" : resolution.function->scope);
    }
  });
  EXPECT_EQ(targets, (sq::Names{"", "Wrong"}));
}
} // namespace

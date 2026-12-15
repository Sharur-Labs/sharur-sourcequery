#include "cli.hpp"
#include "sql.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <utility>

#if defined(__linux__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Number = std::int64_t;
constexpr int routines_per_module = 5;

struct Counts {
  Number files = 0;
  Number lines = 0;
  Number bytes = 0;
};

constexpr std::string_view banner = R"js(export function publish(label) {
  display(label);
  return label;
}
)js";

std::string header(Number module) {
  constexpr std::array groups{"Geometry", "Typography", "Selection", "Painting", "Budget", "Cache"};
  constexpr std::array fields{"width",   "height", "left",     "top",     "right",  "bottom",
                              "padding", "margin", "baseline", "advance", "stride", "offset",
                              "count",   "limit",  "weight",   "flags"};
  constexpr std::array modes{"New",    "Loading", "Measuring", "Arranging", "Painting", "Visible",
                             "Hidden", "Invalid", "Updated",   "Cached",    "Deferred", "Pending",
                             "Active", "Idle",    "Complete",  "Discarded"};
  std::ostringstream out;
  out << "#pragma once\nnamespace unit" << module << " {\n";
  for (const auto *group : groups) {
    out << "struct " << group << "Metrics {\n";
    for (const auto *field : fields) {
      out << "  int " << field << " = 0;\n";
    }
    out << "};\n";
  }
  out << "enum class LayoutMode {\n";
  for (const auto *mode : modes) {
    out << "  " << mode << ",\n";
  }
  out << "};\n}\n";
  return out.str();
}

std::string cpp(Number module) {
  constexpr std::string_view body = R"cpp((int width, int height) {
  const int minimum = width < height ? width : height;
  const int maximum = width < height ? height : width;
  int lower = minimum > 0 ? minimum : 0;
  const int limit = maximum > 0 ? maximum : 0;
  const int step = limit > 10 ? 3 : 1;
  int score = 0;
  for (int cursor = lower; cursor < limit; cursor += step) {
    const int distance = limit - cursor;
    if (distance < step) {
      score += distance;
    } else {
      score += step;
    }
    if (score > 64) {
      break;
    }
  }
  if (lower > limit) {
    lower = limit;
  }
  if (score == 0) {
    score = lower;
  }
  return normalize(smooth(score, lower));
}
)cpp";
  std::ostringstream out;
  out << "namespace unit" << module << " {\nint normalize(int);\nint smooth(int, int);\n";
  for (int block = 0; block < routines_per_module; ++block) {
    out << "int measure" << block << body;
  }
  out << "}\n";
  return out.str();
}

std::string script() {
  constexpr std::string_view body = R"js((width, height) {
  const lower = width < height ? width : height;
  const upper = width < height ? height : width;
  const step = upper > 10 ? 3 : 1;
  const count = lower > 0 ? lower : 0;
  const limit = upper > 0 ? upper : 0;
  let score = 0;
  for (let cursor = count; cursor < limit; cursor += step) {
    const remaining = limit - cursor;
    if (remaining < step) {
      score += remaining;
    } else {
      score += step;
    }
    if (score > 64) {
      break;
    }
  }
  if (score === 0) {
    score = count;
  }
  const rounded = Math.round(score);
  return rounded < limit ? rounded : limit;
}
)js";
  std::ostringstream out;
  out << R"js(import { publish } from "../banner.js";
export function preview(name) {
  const label = name;
  publish(label);
  return label;
}
)js";
  for (int block = 0; block < routines_per_module; ++block) {
    out << "export function measure" << block << body;
  }
  return out.str();
}

std::string python() {
  constexpr std::string_view body = R"py((width, height):
    lower = width if width < height else height
    upper = height if width < height else width
    if lower < 0:
        lower = 0
    if upper < 0:
        upper = 0
    step = 3 if upper > 10 else 1
    score = 0
    cursor = lower
    while cursor < upper:
        remaining = upper - cursor
        if remaining < step:
            score += remaining
        else:
            score += step
        if score > 64:
            break
        cursor += step
    if score == 0:
        score = lower
    if score > upper:
        score = upper
    return round(score)

)py";
  std::ostringstream out;
  for (int block = 0; block < routines_per_module; ++block) {
    out << "def measure" << block << body;
  }
  return out.str();
}

void write_source(const fs::path &path, std::string_view source, Counts &counts) {
  std::ofstream out(path, std::ios::binary);
  out.exceptions(std::ios::badbit | std::ios::failbit);
  out.write(source.data(), static_cast<std::streamsize>(source.size()));
  out.close();
  ++counts.files;
  counts.lines += std::count(source.begin(), source.end(), '\n');
  counts.bytes += static_cast<Number>(source.size());
}

struct Fixture {
  Counts headers;
  Counts implementation;
  Counts javascript;
  Counts python;
};

Fixture generate(const fs::path &root, Number files) {
  if (!fs::create_directories(root)) {
    throw std::invalid_argument("The fixture directory must not already exist: " + root.string());
  }
  Fixture fixture;
  write_source(root / "banner.js", banner, fixture.javascript);
  const auto script_body = script();
  const auto python_body = python();
  fs::path directory;
  constexpr Number shard_size = 512;
  for (Number module = 0; module < files - 1; ++module) {
    if (module % shard_size == 0) {
      directory = root / ("part" + std::to_string(module / shard_size));
      fs::create_directory(directory);
    }
    const auto name = "unit" + std::to_string(module);
    const auto kind = module % 20;
    if (kind == 0) {
      write_source(directory / (name + ".js"), script_body, fixture.javascript);
    } else if (kind == 1) {
      write_source(directory / (name + ".py"), python_body, fixture.python);
    } else if (kind <= 7) {
      write_source(directory / (name + ".cpp"), cpp(module), fixture.implementation);
    } else {
      write_source(directory / (name + ".hpp"), header(module), fixture.headers);
    }
  }
  return fixture;
}

std::optional<double> peak_rss_mib() {
#if defined(__linux__) || defined(__APPLE__)
  rusage usage{};
  if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(__APPLE__)
    return static_cast<double>(usage.ru_maxrss) / (1024.0 * 1024.0);
#else
    // glibc exposes this named getrusage field through an anonymous union.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    return static_cast<double>(usage.ru_maxrss) / 1024.0;
#endif
  }
#endif
  return std::nullopt;
}

void phase(std::string_view name, Clock::time_point start) {
  const auto seconds = std::chrono::duration<double>(Clock::now() - start).count();
  std::cout << name << " seconds=" << seconds << " peak_rss_mib=";
  if (const auto peak = peak_rss_mib()) {
    std::cout << *peak;
  } else {
    std::cout << "unavailable";
  }
  std::cout << '\n' << std::flush;
}

Number count_arg(std::string_view text) {
  Number count = 0;
  const auto *end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, count);
  if (parsed.ec != std::errc{} || parsed.ptr != end || count < 2) {
    throw std::invalid_argument("FILE_COUNT must be an integer of at least 2");
  }
  return count;
}

void print_counts(std::string_view name, Counts counts) {
  std::cout << name << " files=" << counts.files << " lines=" << counts.lines
            << " source_bytes=" << counts.bytes << '\n';
}

using IndexCounts = std::array<Number, 4>;

IndexCounts expected_counts(const Fixture &fixture) {
  const auto files = fixture.headers.files + fixture.implementation.files +
                     fixture.javascript.files + fixture.python.files;
  const auto cpp_functions = routines_per_module * fixture.implementation.files;
  const auto js_modules = fixture.javascript.files - 1;
  const auto script_functions =
      (routines_per_module + 1) * js_modules + routines_per_module * fixture.python.files + 1;
  // Headers add no definitions. Each script function has one single-argument call.
  // Each C++ function calls normalize(smooth(score, lower)), with three arguments in total.
  return {files, cpp_functions + script_functions, 2 * cpp_functions + script_functions,
          3 * cpp_functions + script_functions};
}

std::string describe_counts(const IndexCounts &counts) {
  return "files=" + std::to_string(counts[0]) + " functions=" + std::to_string(counts[1]) +
         " calls=" + std::to_string(counts[2]) + " arguments=" + std::to_string(counts[3]);
}

void run(const fs::path &root, Number file_count) {
  const auto overall = Clock::now();
  const auto fixture = generate(root, file_count);
  phase("generation", overall);
  print_counts("cpp_headers", fixture.headers);
  print_counts("cpp_sources", fixture.implementation);
  print_counts("javascript", fixture.javascript);
  print_counts("python", fixture.python);
  print_counts("total", {file_count,
                         fixture.headers.lines + fixture.implementation.lines +
                             fixture.javascript.lines + fixture.python.lines,
                         fixture.headers.bytes + fixture.implementation.bytes +
                             fixture.javascript.bytes + fixture.python.bytes});

  const auto discovery_start = Clock::now();
  std::ostringstream warnings;
  auto sources = sq::discover(root, warnings);
  phase("discover_parse", discovery_start);
  if (sources.size() != static_cast<std::size_t>(file_count) || !warnings.str().empty() ||
      std::any_of(sources.begin(), sources.end(),
                  [](const auto &file) { return file.has_errors; })) {
    throw std::runtime_error("Generated source was not indexed completely. " + warnings.str());
  }

  const auto index_start = Clock::now();
  // The lifecycle implementation takes ownership. This also builds against the earlier reference
  // API. NOLINTNEXTLINE(performance-move-const-arg)
  sq::QueryEngine index(std::move(sources));
  phase("sql_index", index_start);
  const auto query_start = Clock::now();
  const auto totals = index.query(R"sql(
SELECT (SELECT count(*) FROM files), (SELECT count(*) FROM functions),
       (SELECT count(*) FROM calls), (SELECT count(*) FROM arguments)
)sql");
  const auto &row = totals.rows.at(0);
  const IndexCounts actual{std::get<Number>(row.at(0)), std::get<Number>(row.at(1)),
                           std::get<Number>(row.at(2)), std::get<Number>(row.at(3))};
  const auto expected = expected_counts(fixture);
  if (actual != expected) {
    throw std::runtime_error("Index totals differ. Expected " + describe_counts(expected) +
                             "; actual " + describe_counts(actual) + '.');
  }
  std::cout << "indexed " << describe_counts(actual) << '\n';
  const auto exact = index.query("SELECT count(*) FROM calls WHERE callee = :callee;",
                                 {{"callee", std::string("publish")}});
  const auto matches = std::get<Number>(exact.rows.at(0).at(0));
  if (matches != fixture.javascript.files - 1) {
    throw std::runtime_error(
        "Exact publish call count did not match the number of generated callers");
  }
  phase("counts_and_exact_query", query_start);

  const auto trace_start = Clock::now();
  const auto trace = index.query(
      "TRACE PARAMETER 'name' IN 'preview' FILE 'part0/unit0.js' TO 'display' DEPTH 2;");
  if (trace.truncated || trace.rows.size() != 1) {
    throw std::runtime_error("Expected one cross-file trace result");
  }
  const auto &hop = trace.rows.front();
  if (std::get<Number>(hop.at(0)) != 2 || std::get<std::string>(hop.at(1)) != "part0/unit0.js" ||
      std::get<std::string>(hop.at(5)) != "banner.js" ||
      std::get<std::string>(hop.at(6)) != "publish" ||
      std::get<std::string>(hop.at(9)) != "display" ||
      std::get<std::string>(hop.at(11)) != "label") {
    throw std::runtime_error("Cross-file trace did not reach the expected caller and argument");
  }
  phase("cross_file_query", trace_start);
  std::cout << "verified publish_matches=" << matches << " cross_file_hops=2\n";
  phase("overall", overall);
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    std::cerr << "Usage: scale_benchmark NEW_FIXTURE_DIRECTORY FILE_COUNT\n";
    return 2;
  }
  try {
    run(argv[1], count_arg(argv[2]));
    return 0;
  } catch (const std::exception &error) {
    sq::detail::diagnostic(std::cerr, "error", error.what());
    return 1;
  }
}

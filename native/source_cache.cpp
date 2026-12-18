#include "source_cache.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <utility>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace sq {
namespace {
namespace fs = std::filesystem;

// Bump this for incompatible format, extraction, or language grammar changes.
constexpr std::string_view format = "SQSC\x06";
constexpr std::size_t max_entry_bytes = std::size_t{64} * 1024 * 1024;
// Keep these static spellings in sync with lifecycle_syntax::branch_arm and
// Ruby's branch extraction. BranchArm's views outlive the deserialization buffer.
constexpr std::array<std::string_view, 17> branch_labels = {
    "if",           "elif",          "else",            "do",             "loop",
    "default",      "case",          "unless",          "elsif",          "conditional",
    "if_modifier",  "unless_modifier", "while",         "until",          "for",
    "while_modifier", "until_modifier"};

struct InvalidEntry {};

std::uint64_t checksum(std::string_view bytes) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (unsigned char byte : bytes) {
    hash = (hash ^ byte) * 1099511628211ULL;
  }
  return hash;
}

std::string entry_name(std::string_view identity) {
  constexpr std::string_view hex = "0123456789abcdef";
  auto hash = checksum(identity);
  std::string name(16, '0');
  for (auto digit = name.rbegin(); digit != name.rend(); ++digit) {
    *digit = hex[hash & 15];
    hash >>= 4;
  }
  return name;
}

template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const SyntaxFact *) {
  archive(value.table, value.owner, value.line, value.column, value.fields);
}

// These field lists are used by both the writer and the reader. SourceFile's
// argument_source is recovered from the verified bytes when any argument needs it.
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const SourceFile *) {
  archive(value.functions, value.has_errors, value.imports, value.package, value.receiver_types,
          value.python_bases, value.cpp_call_names, value.cpp_classes, value.cpp_local_classes,
          value.cpp_bases, value.cpp_declared_members, value.cpp_static_members,
          value.cpp_blocked_members, value.cpp_return_blocked_factories, value.cpp_fields,
          value.cpp_field_receivers, value.facts);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const Function *) {
  archive(value.name, value.line, value.column, value.end_line, value.parameters, value.calls,
          value.assignments, value.eligible, value.file_local, value.static_member, value.scope,
          value.exports, value.returns, value.parameter_uses, value.parameter_use_aliases,
          value.cpp_template, value.member, value.cpp_return_type,
          value.preprocessor, value.in_unsafe, value.return_kind);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const CppReturnType *) {
  archive(value.owner, value.scope, value.pointer);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const CppField *) {
  archive(value.owner, value.name, value.type, value.pointer, value.file_local);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const CppFieldStep *) {
  archive(value.name, value.pointer);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const CppFieldReceiver *) {
  archive(value.type, value.fields, value.pointer);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const CppBase *) {
  archive(value.owner, value.base, value.final_class);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const Import *) {
  archive(value.local, value.module, value.member);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const Parameter *) {
  archive(value.name, value.position, value.line, value.column, value.kind,
          value.preprocessor);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const Call *) {
  archive(value.callee, value.line, value.column, value.arguments, value.supported, value.offset,
          value.end_offset, value.branches, value.receiver, value.cpp_name,
          value.cpp_receiver_initializer, value.cpp_field_receiver, value.cpp_receiver_pointer,
          value.preprocessor, value.in_unsafe, value.boundary_sink, value.import_path,
          value.string_comparison, value.dispatch_kind, value.dispatch_target);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const Argument *) {
  archive(value.text, value.position, value.line, value.column, value.offset, value.identifiers,
          value.kind, value.keyword_offset, value.keyword_length, value.original_text_length,
          value.keyword_key, value.splat);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const Assignment *) {
  archive(value.name, value.identifiers, value.offset, value.scope_end, value.line, value.column,
          value.result_call, value.branches,
          value.preprocessor);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const ReturnValue *) {
  archive(value.line, value.column, value.offset, value.identifiers, value.result_call,
          value.branches, value.end_offset,
          value.preprocessor);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const CallSite *) {
  archive(value.offset, value.end_offset);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const BranchArm *) {
  archive(value.control_offset, value.offset, value.end_offset, value.line, value.column,
          value.exhaustive_arms, value.label);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const ParameterAlias *) {
  archive(value.assignment, value.previous);
}
template <typename Archive, typename Record>
void fields(Archive &archive, Record &value, const ParameterUse *) {
  archive(value.parameter, value.line, value.column, value.argument, value.alias);
}

class Writer {
public:
  template <typename... Values> void operator()(const Values &...values) {
    (write(values), ...);
  }

  [[nodiscard]] std::string_view bytes() const { return bytes_; }

private:
  void append(std::string_view bytes) {
    if (bytes.size() > max_entry_bytes - bytes_.size()) {
      throw InvalidEntry{};
    }
    bytes_.append(bytes);
  }

  void write(std::uint32_t value) {
    std::array<char, detail::max_varint_bytes> bytes{};
    const auto *end = detail::encode_varint(bytes.data(), value);
    append({bytes.data(), static_cast<std::size_t>(end - bytes.data())});
  }
  void write(int value) { write(static_cast<std::uint32_t>(value)); }
  void write(bool value) { write(static_cast<std::uint32_t>(value)); }
  void write(BindingKind value) { write(static_cast<std::uint32_t>(value)); }

  void write_count(std::size_t value) {
    if (value > max_entry_bytes) {
      throw InvalidEntry{};
    }
    write(static_cast<std::uint32_t>(value));
  }

  void write(std::string_view value) {
    write_count(value.size());
    append(value);
  }
  void write(const std::string &value) { write(std::string_view(value)); }

  template <typename Value> void write(const std::vector<Value> &values) {
    write_count(values.size());
    for (const auto &value : values) {
      write(value);
    }
  }
  template <typename Value> void write(const std::optional<Value> &value) {
    write(value.has_value());
    if (value) {
      write(*value);
    }
  }

  void write(const Identifiers &values) {
    write_count(static_cast<std::size_t>(std::distance(values.begin(), values.end())));
    for (const auto value : values) {
      write(value);
    }
  }
  void write(const ParameterUses &values) {
    write_count(values.size());
    values.for_each([&](const ParameterUse &value) { write(value); });
  }
  template <typename Record> void write(const Record &value) { fields(*this, value, &value); }

  std::string bytes_;
};

class Reader {
public:
  explicit Reader(std::string_view bytes) : bytes_(bytes) {}

  template <typename... Values> void operator()(Values &...values) { (read(values), ...); }

  [[nodiscard]] bool done() const { return bytes_.empty(); }

  [[nodiscard]] std::string_view text() {
    const auto length = count();
    const auto value = bytes_.substr(0, length);
    bytes_.remove_prefix(length);
    return value;
  }

private:
  // Cache bytes may be damaged. The internal varint decoder assumes valid,
  // complete data, so check every byte and the final shift here.
  [[nodiscard]] std::uint32_t number() {
    std::uint32_t value = 0;
    for (unsigned shift = 0; shift < 32; shift += 7) {
      if (bytes_.empty()) {
        break;
      }
      const auto byte = static_cast<unsigned char>(bytes_.front());
      bytes_.remove_prefix(1);
      if (shift == 28 && byte > 15) {
        break;
      }
      value |= static_cast<std::uint32_t>(byte & detail::varint_payload) << shift;
      if (byte < detail::varint_continuation) {
        return value;
      }
    }
    throw InvalidEntry{};
  }

  [[nodiscard]] std::size_t count() {
    const auto value = number();
    // Each item has at least one serialized byte, even if it is empty.
    if (value > bytes_.size()) {
      throw InvalidEntry{};
    }
    return value;
  }

  void read(std::uint32_t &value) { value = number(); }
  void read(int &value) {
    static_assert(std::numeric_limits<int>::digits == 31);
    const auto encoded = number();
    value = encoded <= static_cast<std::uint32_t>(std::numeric_limits<int>::max())
                ? static_cast<int>(encoded)
                : -1 - static_cast<int>(std::numeric_limits<std::uint32_t>::max() - encoded);
  }
  void read(bool &value) {
    const auto encoded = number();
    if (encoded > 1) {
      throw InvalidEntry{};
    }
    value = encoded != 0;
  }
  void read(BindingKind &value) {
    const auto encoded = number();
    if (encoded > static_cast<std::uint32_t>(BindingKind::unsupported)) {
      throw InvalidEntry{};
    }
    value = static_cast<BindingKind>(encoded);
  }
  void read(std::string &value) { value = text(); }
  void read(std::string_view &value) {
    const auto spelling = text();
    const auto known = std::find(branch_labels.begin(), branch_labels.end(), spelling);
    if (known == branch_labels.end()) {
      throw InvalidEntry{};
    }
    value = *known;
  }

  template <typename Value, typename Append> void read_list(Append append) {
    for (auto remaining = count(); remaining != 0; --remaining) {
      Value value{};
      read(value);
      append(std::move(value));
    }
  }
  template <typename Value> void read(std::vector<Value> &values) {
    read_list<Value>([&](Value &&value) { values.push_back(std::move(value)); });
  }
  template <typename Value> void read(std::optional<Value> &value) {
    bool present{};
    read(present);
    if (present) {
      read(value.emplace());
    }
  }
  void read(Identifiers &values) {
    for (auto remaining = count(); remaining != 0; --remaining) {
      values.append(text());
    }
  }
  void read(ParameterUses &values) {
    read_list<ParameterUse>([&](const ParameterUse &value) { values.push_back(value); });
  }
  template <typename Record> void read(Record &value) { fields(*this, value, &value); }

  std::string_view bytes_;
};

bool needs_source(const SourceFile &file, std::string_view source) {
  for (const auto &row : file.facts) {
    if (row.owner > file.functions.size() || row.line <= 0 || row.column <= 0) {
      throw InvalidEntry{};
    }
  }
  bool needed = false;
  for (const auto &function : file.functions) {
    if (function.cpp_return_type.owner > file.receiver_types.size()) {
      throw InvalidEntry{};
    }
    std::size_t argument_count = 0;
    for (const auto &call : function.calls) {
      if (call.receiver > file.receiver_types.size() || call.cpp_name > file.cpp_call_names.size() ||
          call.cpp_field_receiver > file.cpp_field_receivers.size()) {
        throw InvalidEntry{};
      }
      if (const auto &site = call.cpp_receiver_initializer;
          site && (site->offset >= site->end_offset || site->end_offset > call.offset)) {
        throw InvalidEntry{};
      }
      argument_count += call.arguments.size();
      for (const auto &argument : call.arguments) {
        if (argument.keyword_offset > argument.text.size() ||
            argument.keyword_length > argument.text.size() - argument.keyword_offset) {
          throw InvalidEntry{};
        }
        if (argument.original_text_length != 0) {
          if (argument.offset > source.size() ||
              argument.original_text_length > source.size() - argument.offset ||
              argument.text.size() > argument.original_text_length ||
              source.substr(argument.offset, argument.text.size()) != argument.text) {
            throw InvalidEntry{};
          }
          needed = true;
        }
      }
    }
    std::size_t alias_id = 0;
    for (const auto &alias : function.parameter_use_aliases) {
      if (alias.assignment >= function.assignments.size() || alias.previous > alias_id) {
        throw InvalidEntry{};
      }
      ++alias_id;
    }
    function.parameter_uses.for_each([&](const ParameterUse &use) {
      if (use.parameter >= function.parameters.size() || use.argument > argument_count ||
          use.alias > function.parameter_use_aliases.size()) {
        throw InvalidEntry{};
      }
    });
  }
  return needed;
}

void write_number(char *bytes, std::uint64_t value) {
  for (int i = 0; i < 8; ++i) {
    bytes[i] = static_cast<char>(value & 255);
    value >>= 8;
  }
}

std::uint64_t read_number(std::istream &stream) {
  std::array<char, 8> bytes{};
  if (!stream.read(bytes.data(), bytes.size())) {
    throw InvalidEntry{};
  }
  std::uint64_t value = 0;
  for (auto byte = bytes.rbegin(); byte != bytes.rend(); ++byte) {
    value = (value << 8) | static_cast<unsigned char>(*byte);
  }
  return value;
}

bool matches_source(std::istream &stream, std::string_view source) {
  std::array<char, 16 * 1024> buffer{};
  while (!source.empty()) {
    const auto count = std::min(buffer.size(), source.size());
    if (!stream.read(buffer.data(), static_cast<std::streamsize>(count)) ||
        std::string_view(buffer.data(), count) != source.substr(0, count)) {
      return false;
    }
    source.remove_prefix(count);
  }
  return true;
}

// Each writer creates its own private file on the destination filesystem. The
// rename publishes the entire closed file at once, even across processes.
class StagedEntry {
public:
  explicit StagedEntry(const fs::path &directory) {
    static std::atomic<std::uint64_t> next{0};
    const auto time = std::chrono::steady_clock::now().time_since_epoch().count();
    for (int attempt = 0; attempt < 8; ++attempt) {
      auto candidate = directory / (".pending-" + std::to_string(time) + "-" +
                                    std::to_string(next.fetch_add(1, std::memory_order_relaxed)));
#ifdef _WIN32
      auto file = candidate / "entry";
      if (fs::create_directory(candidate)) {
        directory_ = std::move(candidate);
        file_ = std::move(file);
        stream_ = _wfopen(file_.c_str(), L"wb");
        return;
      }
#else
      const int fd = ::open(candidate.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
      if (fd != -1) {
        file_ = std::move(candidate);
        stream_ = ::fdopen(fd, "wb");
        if (stream_ == nullptr) {
          ::close(fd);
        }
        return;
      }
      if (errno != EEXIST) {
        break;
      }
#endif
    }
    throw InvalidEntry{};
  }

  ~StagedEntry() {
    if (stream_ != nullptr) {
      std::fclose(stream_);
    }
    std::error_code ignored;
    if (!file_.empty()) {
      fs::remove(file_, ignored);
    }
#ifdef _WIN32
    fs::remove(directory_, ignored);
#endif
  }

  StagedEntry(const StagedEntry &) = delete;
  StagedEntry &operator=(const StagedEntry &) = delete;

  void publish(const fs::path &destination, std::string_view source, std::string_view payload) {
    if (stream_ == nullptr) {
      return;
    }
    std::array<char, format.size() + 24> header{};
    std::copy(format.begin(), format.end(), header.begin());
    auto *numbers = header.data() + format.size();
    write_number(numbers, source.size());
    write_number(numbers + 8, payload.size());
    write_number(numbers + 16, checksum(payload));
    const auto write = [&](std::string_view bytes) {
      return bytes.empty() || std::fwrite(bytes.data(), 1, bytes.size(), stream_) == bytes.size();
    };
    const bool written = write({header.data(), header.size()}) && write(source) && write(payload);
    if (std::fclose(std::exchange(stream_, nullptr)) == 0 && written) {
      fs::rename(file_, destination);
      file_.clear();
    }
  }

private:
#ifdef _WIN32
  fs::path directory_;
#endif
  fs::path file_;
  std::FILE *stream_ = nullptr;
};

} // namespace

SourceCache::SourceCache(fs::path cache_directory, const fs::path &canonical_root)
    : root_(canonical_root.generic_u8string()) {
  if (cache_directory.empty()) {
    return;
  }
  std::error_code error;
  const auto directory = fs::absolute(cache_directory, error).lexically_normal();
  if (!error) {
    auto candidate = directory / entry_name(root_);
    if (fs::weakly_canonical(candidate, error) == candidate && !error) {
      directory_ = std::move(candidate);
    }
  }
}

fs::path SourceCache::entry_path(std::string_view relative_path) const {
  return directory_ / (entry_name(relative_path) + ".sqcache");
}

std::optional<SourceFile> SourceCache::load(std::string_view relative_path, std::string_view language,
                                            std::string_view source) const {
  if (directory_.empty() || source.size() > max_entry_bytes) {
    return std::nullopt;
  }
  try {
    const auto path = entry_path(relative_path);
    if (!fs::is_directory(fs::symlink_status(directory_)) ||
        !fs::is_regular_file(fs::symlink_status(path))) {
      return std::nullopt;
    }
    std::ifstream stream(path, std::ios::binary);
    std::array<char, format.size()> header{};
    if (!stream.read(header.data(), header.size()) ||
        std::string_view(header.data(), header.size()) != format ||
        read_number(stream) != source.size()) {
      return std::nullopt;
    }
    const auto payload_size = read_number(stream);
    const auto payload_hash = read_number(stream);
    if (payload_size > max_entry_bytes || !matches_source(stream, source)) {
      return std::nullopt;
    }
    const auto payload_begin = stream.tellg();
    stream.seekg(0, std::ios::end);
    if (!stream || stream.tellg() - payload_begin != static_cast<std::streamoff>(payload_size)) {
      return std::nullopt;
    }
    stream.seekg(payload_begin);
    std::string payload(static_cast<std::size_t>(payload_size), '\0');
    if (!stream.read(payload.data(), static_cast<std::streamsize>(payload.size())) ||
        stream.peek() != std::char_traits<char>::eof() || stream.bad() ||
        checksum(payload) != payload_hash) {
      return std::nullopt;
    }
    Reader reader(payload);
    if (reader.text() != root_ || reader.text() != relative_path || reader.text() != language) {
      return std::nullopt;
    }
    SourceFile file;
    file.path = relative_path;
    file.language = language;
    reader(file);
    if (!reader.done()) {
      return std::nullopt;
    }
    if (needs_source(file, source)) {
      file.argument_source = std::make_shared<const std::string>(source);
    }
    return file;
  } catch (const InvalidEntry &) {
    return std::nullopt;
  } catch (const fs::filesystem_error &) {
    return std::nullopt;
  } catch (const std::bad_alloc &) {
    return std::nullopt;
  }
}

void SourceCache::store(const SourceFile &file, std::string_view source) const {
  if (directory_.empty() || source.size() > max_entry_bytes) {
    return;
  }
  try {
    Writer writer;
    writer(root_, file.path, file.language, file);
    const auto payload = writer.bytes();

    const auto status = fs::symlink_status(directory_);
    if (fs::is_symlink(status)) {
      return;
    }
    if (!fs::is_directory(status)) {
      fs::create_directories(directory_);
    }
    StagedEntry(directory_).publish(entry_path(file.path), source, payload);
  } catch (const InvalidEntry &) {
  } catch (const fs::filesystem_error &) {
  } catch (const std::bad_alloc &) {
  }
}

} // namespace sq

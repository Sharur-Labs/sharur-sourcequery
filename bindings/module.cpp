#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include "native/cli.hpp"
#include "native/sql.hpp"
#include "native/tree.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <type_traits>
#include <utility>

namespace {
constexpr char capsule_name[] = "sourcequery.Index";

struct State {
  std::mutex mutex;
  std::unique_ptr<sq::QueryEngine> engine;
  std::vector<sq::Rule> rules;
};

struct Release {
  void operator()(PyObject *object) const { Py_DECREF(object); }
};
using PyRef = std::unique_ptr<PyObject, Release>;

class AllowThreads {
public:
  AllowThreads() : thread_(PyEval_SaveThread()) {}
  ~AllowThreads() { PyEval_RestoreThread(thread_); }
  AllowThreads(const AllowThreads &) = delete;
  AllowThreads &operator=(const AllowThreads &) = delete;

private:
  PyThreadState *thread_;
};

PyObject *text(std::string_view value, const char *errors = "strict") {
  return PyUnicode_DecodeUTF8(value.data(), static_cast<Py_ssize_t>(value.size()), errors);
}

void set_error(PyObject *type, const char *message) {
  const PyRef value(text(message, "replace"));
  if (value) {
    PyErr_SetObject(type, value.get());
  }
}

template <typename Function>
PyObject *translate_errors(Function run, PyObject *default_error = PyExc_RuntimeError) {
  try {
    return run();
  } catch (const sq::QueryError &error) {
    set_error(PyExc_ValueError, error.what());
  } catch (const std::bad_alloc &) {
    PyErr_NoMemory();
  } catch (const std::exception &error) {
    set_error(default_error, error.what());
  } catch (...) {
    PyErr_SetString(PyExc_RuntimeError, "Unknown native Sourcequery error.");
  }
  return nullptr;
}

State *state_for(PyObject *capsule) {
  return static_cast<State *>(PyCapsule_GetPointer(capsule, capsule_name));
}

void delete_state(PyObject *capsule) { delete state_for(capsule); }

PyObject *open_index(PyObject *, PyObject *path_argument) {
  PyObject *encoded = nullptr;
  if (PyUnicode_FSConverter(path_argument, &encoded) == 0) {
    return nullptr;
  }
  const PyRef path_bytes(encoded);
  return translate_errors([&]() -> PyObject * {
    const std::filesystem::path path(PyBytes_AS_STRING(path_bytes.get()));
    std::ostringstream warnings;
    auto state = std::make_unique<State>();
    {
      const AllowThreads unlocked;
      state->engine = std::make_unique<sq::QueryEngine>(sq::discover(path, warnings, &state->rules));
    }
    if (PyErr_CheckSignals() < 0) {
      return nullptr;
    }
    const PyRef capsule(PyCapsule_New(state.get(), capsule_name, delete_state));
    if (!capsule) {
      return nullptr;
    }
    state.release();
    const PyRef diagnostic(text(warnings.str()));
    return diagnostic ? PyTuple_Pack(2, capsule.get(), diagnostic.get()) : nullptr;
  }, PyExc_OSError);
}

PyObject *close_index(PyObject *, PyObject *capsule) {
  auto *state = state_for(capsule);
  if (state == nullptr) {
    return nullptr;
  }
  return translate_errors([&]() -> PyObject * {
    {
      const AllowThreads unlocked;
      const std::lock_guard lock(state->mutex);
      state->engine.reset();
    }
    Py_RETURN_NONE;
  });
}

std::optional<std::string> read_text(PyObject *object) {
  Py_ssize_t size = 0;
  const char *value = PyUnicode_AsUTF8AndSize(object, &size);
  if (value == nullptr) {
    return std::nullopt;
  }
  return std::string(value, static_cast<std::size_t>(size));
}

std::optional<sq::Value> read_value(PyObject *object) {
  if (object == Py_None) {
    return std::monostate{};
  }
  if (PyLong_Check(object)) {
    const auto value = PyLong_AsLongLong(object);
    if (value == -1 && PyErr_Occurred()) {
      return std::nullopt;
    }
    return static_cast<std::int64_t>(value);
  }
  if (PyFloat_Check(object)) {
    return PyFloat_AS_DOUBLE(object);
  }
  if (PyUnicode_Check(object)) {
    if (auto value = read_text(object)) {
      return std::move(*value);
    }
    return std::nullopt;
  }
  if (PyBytes_Check(object)) {
    const auto *data = reinterpret_cast<const unsigned char *>(PyBytes_AS_STRING(object));
    return sq::Blob(data, data + PyBytes_GET_SIZE(object));
  }
  PyErr_SetString(PyExc_TypeError, "Bindings must be None, int, float, str, or bytes.");
  return std::nullopt;
}

bool read_bindings(PyObject *dictionary, sq::Bindings &bindings) {
  Py_ssize_t position = 0;
  PyObject *key = nullptr;
  PyObject *value = nullptr;
  while (PyDict_Next(dictionary, &position, &key, &value)) {
    if (!PyUnicode_Check(key)) {
      PyErr_SetString(PyExc_TypeError, "Binding names must be strings.");
      return false;
    }
    auto name = read_text(key);
    if (!name) {
      return false;
    }
    auto scalar = read_value(value);
    if (!scalar) {
      return false;
    }
    bindings.emplace(std::move(*name), std::move(*scalar));
  }
  return true;
}

template <typename Sequence, typename Convert>
PyObject *tuple_of(const Sequence &items, Convert convert) {
  PyRef tuple(PyTuple_New(static_cast<Py_ssize_t>(items.size())));
  if (!tuple) {
    return nullptr;
  }
  Py_ssize_t index = 0;
  for (const auto &item : items) {
    auto *value = convert(item);
    if (value == nullptr) {
      return nullptr;
    }
    PyTuple_SET_ITEM(tuple.get(), index++, value);
  }
  return tuple.release();
}

PyObject *write_value(const sq::Value &value) {
  return std::visit([](const auto &part) -> PyObject * {
    using Type = std::decay_t<decltype(part)>;
    if constexpr (std::is_same_v<Type, std::monostate>) {
      Py_RETURN_NONE;
    } else if constexpr (std::is_same_v<Type, std::int64_t>) {
      return PyLong_FromLongLong(part);
    } else if constexpr (std::is_same_v<Type, double>) {
      return PyFloat_FromDouble(part);
    } else if constexpr (std::is_same_v<Type, std::string>) {
      return text(part);
    } else {
      return PyBytes_FromStringAndSize(reinterpret_cast<const char *>(part.data()),
                                       static_cast<Py_ssize_t>(part.size()));
    }
  }, value);
}

PyObject *write_result(const sq::Result &result, const std::vector<sq::RuleLabel> &labels) {
  const PyRef columns(tuple_of(result.columns, [](const std::string &name) { return text(name); }));
  if (!columns) {
    return nullptr;
  }
  const PyRef rows(tuple_of(result.rows, [](const auto &row) { return tuple_of(row, write_value); }));
  if (!rows) {
    return nullptr;
  }
  const PyRef trace_rows(tuple_of(result.trace_rows, [](const sq::TraceRow &row) {
    return Py_BuildValue("(LLLLs#s#)", static_cast<long long>(row.origin_id),
                         static_cast<long long>(row.origin_line),
                         static_cast<long long>(row.origin_column),
                         static_cast<long long>(row.call_column), row.argument_path.data(),
                         static_cast<Py_ssize_t>(row.argument_path.size()), row.parent_chain.data(),
                         static_cast<Py_ssize_t>(row.parent_chain.size()));
  }));
  if (!trace_rows) {
    return nullptr;
  }
  const PyRef matches(tuple_of(labels, [](const sq::RuleLabel &label) {
    return Py_BuildValue("(ns#s#s#LL)", static_cast<Py_ssize_t>(label.row + 1),
                         label.name.data(), static_cast<Py_ssize_t>(label.name.size()),
                         label.message.data(), static_cast<Py_ssize_t>(label.message.size()),
                         label.path.data(), static_cast<Py_ssize_t>(label.path.size()),
                         static_cast<long long>(label.line), static_cast<long long>(label.column));
  }));
  if (!matches) {
    return nullptr;
  }
  return PyTuple_Pack(6, columns.get(), rows.get(), result.truncated ? Py_True : Py_False,
                      result.trace ? Py_True : Py_False, trace_rows.get(), matches.get());
}

PyObject *query(PyObject *, PyObject *arguments) {
  PyObject *capsule = nullptr;
  PyObject *sql_argument = nullptr;
  PyObject *dictionary = nullptr;
  if (PyArg_ParseTuple(arguments, "OUO!:query", &capsule, &sql_argument,
                       &PyDict_Type, &dictionary) == 0) {
    return nullptr;
  }
  auto *state = state_for(capsule);
  if (state == nullptr) {
    return nullptr;
  }
  return translate_errors([&]() -> PyObject * {
    const auto sql = read_text(sql_argument);
    sq::Bindings bindings;
    if (!sql || !read_bindings(dictionary, bindings)) {
      return nullptr;
    }
    sq::Result result;
    // Label views borrow the immutable rules and this query's result, both of
    // which stay alive until the Python objects have been created.
    std::vector<sq::RuleLabel> labels;
    {
      const AllowThreads unlocked;
      const std::lock_guard lock(state->mutex);
      if (!state->engine) {
        throw sq::QueryError("Index is closed.");
      }
      result = state->engine->query(*sql, bindings);
      sq::visit_rule_labels(result, state->rules,
                            [&](const sq::RuleLabel &label) { labels.push_back(label); });
    }
    return PyErr_CheckSignals() == 0 ? write_result(result, labels) : nullptr;
  });
}

PyObject *schema(PyObject *, PyObject *) {
  return translate_errors([] { return text(sq::QueryEngine::schema()); });
}

PyMethodDef methods[] = {
    {"open_index", open_index, METH_O, nullptr},
    {"close_index", close_index, METH_O, nullptr},
    {"query", query, METH_VARARGS, nullptr},
    {"schema", schema, METH_NOARGS, nullptr},
    {nullptr, nullptr, 0, nullptr},
};

PyModuleDef module = {
    PyModuleDef_HEAD_INIT, "_native_index", nullptr, 0, methods,
    nullptr, nullptr, nullptr, nullptr,
};
} // namespace

PyMODINIT_FUNC PyInit__native_index() { return PyModule_Create(&module); }

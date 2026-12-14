#include "backend.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <cassert>
#include <stdexcept>

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  auto backend = sq::gui::makeBackend();
  const auto project = backend->index("examples/forwarding");
  assert(project.files.size() == 4);
  const auto &parameter = project.files.at(0).functions.at(0).parameters.at(0);
  assert(parameter.location.path == "compose.js");
  auto result = backend->trace(parameter, 2);
  assert(result.root.name == "greet(name)");
  const auto &first = result.root.children.at(0);
  assert(first.location.path == "compose.js" && first.location.line == 5);
  assert(first.name == "addSalutation(person)" && first.via == "recipient");
  const auto &second = first.children.at(0);
  assert(second.name == "frame(text)" && second.target.path == "frame.js");
  assert(second.status == "terminal" && second.argumentPosition == 1);
  assert(!result.limited && !result.truncated);

  try {
    backend->index("examples/forwarding/compose.js");
    throw std::logic_error("a file was accepted as a directory");
  } catch (const std::runtime_error &) {
    // Failure leaves the indexed project intact.
  }
  assert(backend->trace(parameter, 1).root.children.at(0).status == "depth_limit");
  QTemporaryDir directory;
  assert(directory.isValid());
  QFile source(directory.filePath("overloads.cpp"));
  if (!source.open(QIODevice::WriteOnly)) {
    return 1;
  }
  source.write("void present(int x) { first(x); second(x); }\n"
               "void present(double x) { third(x); }\n");
  source.close();
  const auto overloads = backend->index(directory.path());
  const auto &functions = overloads.files.at(0).functions;
  assert(functions.size() == 2);
  const auto a = backend->trace(functions.at(0).parameters.at(0), 2);
  const auto b = backend->trace(functions.at(1).parameters.at(0), 2);
  assert(a.root.children.size() == 2 && a.root.children.at(1).callee == "second");
  assert(b.root.children.size() == 1 && b.root.children.at(0).callee == "third");
  if (!source.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return 1;
  }
  source.write("void present(int x) {\n");
  for (int call = 0; call < 1002; ++call) {
    source.write("first(x);\n");
  }
  source.write("}\nvoid present(double x) { selected(x); }\n");
  source.close();
  const auto large = backend->index(directory.path());
  const auto &choices = large.files.at(0).functions;
  const auto busy = backend->trace(choices.at(0).parameters.front(), 1);
  assert(busy.truncated && busy.root.children.size() == 1000);
  const auto selected = backend->trace(choices.at(1).parameters.front(), 1);
  assert(!selected.truncated && selected.root.children.size() == 1);
  assert(selected.root.children.front().callee == "selected");
  return 0;
}

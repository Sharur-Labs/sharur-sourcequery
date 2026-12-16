#include "backend.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <cassert>
#include <stdexcept>
#include <string_view>

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  auto backend = sq::gui::makeBackend();
  const auto project = backend->index("examples/forwarding");
  assert(project.files.size() == 4);
  const auto &parameter = project.files.at(0).functions.at(0).parameters.at(0);
  assert(parameter.location.path == "compose.js");
  auto result = backend->trace(parameter);
  assert(result.root.name == "greet(name)");
  const auto &first = result.root.children.at(0);
  assert(first.location.path == "compose.js" && first.location.line == 5);
  assert(first.name == "addSalutation(person)" && first.via == "recipient");
  const auto &second = first.children.at(0);
  assert(second.name == "frame(text)" && second.target.path == "frame.js");
  assert(second.status == "terminal" && second.argumentPosition == 1);

  try {
    backend->index("examples/forwarding/compose.js");
    throw std::logic_error("a file was accepted as a directory");
  } catch (const std::runtime_error &) {
    // Failure leaves the indexed project intact.
  }
  assert(backend->trace(parameter).root.children.at(0).status == "resolved");
  QTemporaryDir directory;
  assert(directory.isValid());
  QFile source(directory.filePath("overloads.cpp"));
  if (!source.open(QIODevice::WriteOnly)) {
    return 1;
  }
  source.write("void present(int x) { first(x); second(x); }\n"
               "void present(double x) { third(x); }\n");
  source.close();
  const auto originalSnapshot = backend->snapshot();
  sq::gui::IndexCancellation cancelled;
  assert(cancelled.cancel());
  bool interrupted = false;
  try {
    backend->index(directory.path(), &cancelled);
  } catch (const std::runtime_error &error) {
    interrupted = std::string_view(error.what()) == "Indexing cancelled";
  }
  assert(interrupted && backend->snapshot() == originalSnapshot);
  assert(backend->trace(parameter).root.name == "greet(name)");

  sq::gui::IndexCancellation completed;
  const auto overloads = backend->index(directory.path(), &completed);
  assert(overloads.generation == project.generation + 1);
  assert(!completed.cancel());
  const auto &functions = overloads.files.at(0).functions;
  assert(functions.size() == 2);
  const auto a = backend->trace(functions.at(0).parameters.at(0));
  const auto b = backend->trace(functions.at(1).parameters.at(0));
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
  const auto busy = backend->trace(choices.at(0).parameters.front());
  assert(busy.root.children.size() == 1002);
  const auto selected = backend->trace(choices.at(1).parameters.front());
  assert(selected.root.children.size() == 1);
  assert(selected.root.children.front().callee == "selected");

  QTemporaryDir chain;
  assert(chain.isValid());
  QFile links(chain.filePath("chain.js"));
  assert(links.open(QIODevice::WriteOnly));
  for (int step = 0; step < 20; ++step) {
    links.write(QStringLiteral("function step%1(x) { step%2(x); }\n")
                    .arg(step).arg(step + 1).toUtf8());
  }
  links.close();
  const auto longChain = backend->index(chain.path());
  const auto deep = backend->trace(longChain.files.front().functions.front().parameters.front());
  auto *node = &deep.root;
  for (int step = 1; step <= 20; ++step) {
    assert(node->children.size() == 1);
    node = &node->children.front();
    assert(node->callee == QStringLiteral("step%1").arg(step));
  }
  assert(node->status == "unresolved" && node->children.empty());
  return 0;
}

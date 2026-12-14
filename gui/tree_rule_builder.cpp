#include "tree_rule_builder.hpp"

#include "window.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>


namespace sq::gui {
namespace {

QString quote(QString text) {
  text.replace(u'\'', QStringLiteral("''"));
  return u'\'' + text + u'\'';
}

struct PredicateControls {
  QWidget *row = new QWidget;
  QComboBox *comparison = new QComboBox(row);
  QSpinBox *threshold = makeStepper();

  PredicateControls(const QString &name, const QString &label, int maximum) {
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    comparison->setObjectName(name + QStringLiteral("Comparison"));
    comparison->setAccessibleName(label + QStringLiteral(" comparison"));
    comparison->addItems({QStringLiteral(">="), QStringLiteral("="), QStringLiteral("<=")});
    threshold->setObjectName(name + QStringLiteral("Threshold"));
    threshold->setAccessibleName(label + QStringLiteral(" threshold"));
    threshold->setRange(1, maximum);
    threshold->setValue(2);
    layout->addWidget(comparison);
    layout->addWidget(threshold, 1);
  }

  QString expression(const QString &measure) const {
    return QStringLiteral("%1 %2 %3").arg(measure, comparison->currentText(), QString::number(threshold->value()));
  }
};

} // namespace

QString buildTreeRule(QWidget *parent) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("treeRuleDialog"));
  dialog.setWindowTitle(QStringLiteral("Build a trace rule"));
  dialog.setMinimumWidth(430);
  auto *form = new QFormLayout(&dialog);
  const auto field = [form](const QString &label, const QString &name, const QString &placeholder = {}) {
    auto *input = new QLineEdit;
    input->setObjectName(name);
    input->setPlaceholderText(placeholder);
    form->addRow(label, input);
    return input;
  };
  auto *id = field(QStringLiteral("Rule ID"), QStringLiteral("treeRuleId"), QStringLiteral("review-forwarding"));
  auto *message = field(QStringLiteral("Message"), QStringLiteral("treeRuleMessage"),
                        QStringLiteral("Inspect this forwarding argument"));
  auto *mode = new QComboBox;
  mode->setObjectName(QStringLiteral("treeRuleMode"));
  mode->addItems({QStringLiteral("Hop"), QStringLiteral("Fanout"), QStringLiteral("Hop and fanout")});
  form->addRow(QStringLiteral("Match"), mode);
  const PredicateControls hop(QStringLiteral("treeRuleHop"), QStringLiteral("Hop"), 16);
  const PredicateControls fanout(QStringLiteral("treeRuleFanout"), QStringLiteral("Fanout"), 1'000'000);
  fanout.row->setToolTip(QStringLiteral("Number of edges under this edge’s parent, including the edge itself."));
  form->addRow(QStringLiteral("Hop"), hop.row);
  form->addRow(QStringLiteral("Fanout"), fanout.row);
  auto *parameter = field(QStringLiteral("Trace parameter"), QStringLiteral("treeRuleParameter"), QStringLiteral("name"));
  auto *function = field(QStringLiteral("Function (optional)"), QStringLiteral("treeRuleFunction"));
  auto *file = field(QStringLiteral("File (optional)"), QStringLiteral("treeRuleFile"),
                     QStringLiteral("Exact index-relative path"));
  auto *depth = makeStepper();
  depth->setObjectName(QStringLiteral("treeRuleDepth"));
  depth->setRange(1, 16);
  depth->setValue(4);
  form->addRow(QStringLiteral("Trace depth"), depth);
  auto *validation = new QLabel;
  validation->setWordWrap(true);
  form->addRow(validation);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  auto *load = buttons->button(QDialogButtonBox::Ok);
  load->setObjectName(QStringLiteral("loadTreeRule"));
  load->setText(QStringLiteral("Load in editor"));
  form->addRow(buttons);

  const auto showPredicates = [&](int selected) {
    form->setRowVisible(hop.row, selected != 1);
    form->setRowVisible(fanout.row, selected != 0);
    dialog.adjustSize();
  };
  QObject::connect(mode, &QComboBox::currentIndexChanged, &dialog, showPredicates);
  showPredicates(mode->currentIndex());
  const auto validate = [&] {
    QString problem;
    if (id->text().isEmpty() || message->text().isEmpty() || parameter->text().isEmpty()) {
      problem = QStringLiteral("Enter a rule ID, message and trace parameter.");
    } else if (id->text().toUtf8().size() > 128) {
      problem = QStringLiteral("The rule ID can contain up to 128 UTF-8 bytes.");
    } else if (message->text().toUtf8().size() > 1024) {
      problem = QStringLiteral("The message can contain up to 1,024 UTF-8 bytes.");
    }
    for (const auto *input : {id, message, parameter, function, file}) {
      if (input->text().contains(u'\0')) problem = QStringLiteral("Remove the NUL character from the rule fields.");
    }
    validation->setText(problem);
    load->setEnabled(problem.isEmpty());
  };
  for (auto *input : {id, message, parameter, function, file}) {
    QObject::connect(input, &QLineEdit::textChanged, &dialog, validate);
  }
  validate();
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  if (dialog.exec() != QDialog::Accepted || !load->isEnabled()) return {};

  const int selected = mode->currentIndex();
  QString rule = QStringLiteral("RULE ") + quote(id->text()) + QStringLiteral(" WHEN ");
  if (selected != 1) rule += hop.expression(QStringLiteral("HOP"));
  if (selected == 2) rule += QStringLiteral(" AND ");
  if (selected != 0) rule += fanout.expression(QStringLiteral("FANOUT"));
  rule += QStringLiteral(" EMIT ") + quote(message->text()) + QStringLiteral(" ON TRACE PARAMETER ") + quote(parameter->text());
  if (!function->text().isEmpty()) rule += QStringLiteral(" IN ") + quote(function->text());
  if (!file->text().isEmpty()) rule += QStringLiteral(" FILE ") + quote(file->text());
  rule += QStringLiteral(" DEPTH %1;").arg(depth->value());
  return rule;
}

} // namespace sq::gui

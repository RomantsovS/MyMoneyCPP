#include "ui/models/filter_texts.h"

#include <chrono>
#include <vector>

#include <QLocale>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QtGlobal>

#include "core/category.h"
#include "core/label.h"

namespace mymoney::ui {
namespace {

// One kind's tree: root categories, then each group followed by its
// categories (indented).
void AppendCategoryChoices(const std::vector<core::Category>& all,
                           core::CategoryKind kind, QVariantList* choices) {
  const auto choice = [](const core::Category& category, bool indented) {
    const QString name = QString::fromStdString(category.name);
    return Choice(category.id.value(),
                  indented ? QStringLiteral("    ") + name : name);
  };
  for (const core::Category& category : all) {
    if (category.kind == kind && !category.is_group &&
        !category.parent_id.has_value()) {
      choices->append(choice(category, false));
    }
  }
  for (const core::Category& group : all) {
    if (group.kind != kind || !group.is_group) {
      continue;
    }
    choices->append(choice(group, false));
    for (const core::Category& category : all) {
      if (category.parent_id == group.id) {
        choices->append(choice(category, true));
      }
    }
  }
}

}  // namespace

QVariantMap Choice(qint64 id, const QString& name) {
  return {
      {QStringLiteral("id"), QVariant::fromValue(id)},
      {QStringLiteral("name"), name},
  };
}

QString ChoiceName(const QVariantList& choices, qint64 id) {
  for (const QVariant& choice : choices) {
    const QVariantMap map = choice.toMap();
    if (map.value(QStringLiteral("id")).toLongLong() == id) {
      return map.value(QStringLiteral("name")).toString().trimmed();
    }
  }
  return {};
}

QVariantList CategoryChoices(const std::vector<core::Category>& all,
                             const QString& any) {
  QVariantList choices{Choice(-1, any)};
  AppendCategoryChoices(all, core::CategoryKind::kExpense, &choices);
  AppendCategoryChoices(all, core::CategoryKind::kIncome, &choices);
  return choices;
}

QVariantList LabelChoices(const std::vector<core::Label>& labels,
                          const QString& any) {
  QVariantList choices{Choice(-1, any)};
  for (const core::Label& label : labels) {
    choices.append(
        Choice(label.id.value(), QString::fromStdString(label.name)));
  }
  return choices;
}

QString MonthTitle(std::chrono::year_month month) {
  QString name = QLocale().standaloneMonthName(
      static_cast<int>(static_cast<unsigned>(month.month())));
  if (!name.isEmpty()) {
    name.front() = name.front().toUpper();
  }
  return QStringLiteral("%1 %2").arg(name).arg(static_cast<int>(month.year()));
}

}  // namespace mymoney::ui

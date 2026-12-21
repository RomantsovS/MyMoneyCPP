#ifndef MYMONEY_IMPORTER_CATALOGUE_PLAN_H_
#define MYMONEY_IMPORTER_CATALOGUE_PLAN_H_

// What the old app's catalogues become in MyMoney (ADR-0026, item 4),
// computed from the backup alone before anything is written.

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/category.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {

struct PlannedAccount {
  OneCRef wallet;
  std::string name;
  core::CurrencyCode currency;
  // All four operation flags off, or marked for deletion: archived once the
  // documents are imported (an archived account gets no new operations).
  bool archive = false;

  friend bool operator==(const PlannedAccount&,
                         const PlannedAccount&) = default;
};

// A category or a group. Groups are at the root; a category is at the root
// or in a group.
struct PlannedCategory {
  std::string name;
  core::CategoryKind kind = core::CategoryKind::kExpense;
  bool is_group = false;
  std::optional<std::size_t> group;  // its index in CataloguePlan::categories

  friend bool operator==(const PlannedCategory&,
                         const PlannedCategory&) = default;
};

struct PlannedNamedItem {  // a person or a label
  OneCRef ref;
  std::string name;

  friend bool operator==(const PlannedNamedItem&,
                         const PlannedNamedItem&) = default;
};

// A 1C category and the kind a document uses it with: the key to the
// MyMoney category a document goes to.
using CategoryUse = std::pair<OneCRef, core::CategoryKind>;

struct CataloguePlan {
  // Every 1C currency that a wallet or a document uses, by its MyMoney code.
  std::map<OneCRef, core::CurrencyCode> currencies;
  std::vector<PlannedAccount> accounts;
  // Groups before their categories, so a group's index is known first.
  std::vector<PlannedCategory> categories;
  std::map<CategoryUse, std::size_t> category_of;
  // The categories of documents without a 1C category (ADR-0026, item 5).
  std::size_t opening_balance = 0;   // income "Opening balance"
  std::size_t debt_written_off = 0;  // expense "Debt written off"
  std::size_t debt_credited = 0;     // income "Debt credited"
  std::vector<PlannedNamedItem> people;
  std::vector<PlannedNamedItem> labels;
  // For the import report: every catalogue entry that is not taken over
  // one-to-one (split, merged, renamed, "(other)", skipped, archived).
  std::vector<std::string> notes;

  friend bool operator==(const CataloguePlan&, const CataloguePlan&) = default;
};

// The kind of category a document books on its Статья, or nullopt when its
// posting does not read the Статья (transfers, Дебет, Кредит, Взаимозачет,
// a write-off or an accrual without one). A Доход on an expense-only
// category is a refund there: expense. A Сторно books like its Основание;
// `basis` is that document, if it is in the backup.
[[nodiscard]] std::optional<core::CategoryKind> CategoryKindOf(
    const OneCOperation& operation, const OneCOperation* basis,
    const std::map<OneCRef, const OneCCategory*>& categories);

// The plan, or kInvalidArgument when the catalogues do not fit the rules:
// an unknown currency that is used, two wallets, people or labels with one
// name, two groups or root categories with one name, a name still taken
// after adding the group's name, a document on a category that is not in
// the backup.
[[nodiscard]] core::Result<CataloguePlan> PlanCatalogues(
    const OneCBackup& backup);

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_CATALOGUE_PLAN_H_

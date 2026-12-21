#ifndef MYMONEY_IMPORTER_REGISTER_CHECK_H_
#define MYMONEY_IMPORTER_REGISTER_CHECK_H_

// The check of ADR-0026, item 9: what the old app's registers held,
// computed from the documents by its own posting rules, against what
// MyMoney shows after the import.

#include <chrono>
#include <cstdint>
#include <map>
#include <set>
#include <utility>

#include "core/error.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/operation_repository.h"
#include "importer/catalogue_import.h"
#include "importer/catalogue_plan.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {

// A register's turnovers per month, in hundredths (OneCAmount).
using MonthlyTurnovers = std::map<std::chrono::year_month, std::int64_t>;

// A Долги key: the person and the currency (labels are summed).
using DebtKey = std::pair<OneCRef, OneCRef>;
// A Затраты key: the category as the catalogue plan maps it, and the
// currency.
using ExpenseKey = std::pair<CategoryUse, OneCRef>;

// The old app's registers, replayed from the documents by its posting code
// (ObjectModule of Операция and ВводОстатков) and nothing else: no rule of
// the import's mapping is used, so a mistake there shows up as a difference.
struct OneCRegisters {
  std::map<OneCRef, MonthlyTurnovers> wallets;      // Кошельки, per wallet
  std::map<DebtKey, MonthlyTurnovers> debts;        // Долги: + the person owes
  std::map<ExpenseKey, MonthlyTurnovers> expenses;  // Затраты: income +
  // The first and the last month with a document.
  std::chrono::year_month first{};
  std::chrono::year_month last{};

  // Differences the import makes on purpose (ADR-0026, item 9): a Сторно
  // of an income reduces that income on its own date, so the wallet differs
  // from the income's month up to the month before the Сторно, and the
  // category in both months.
  std::map<OneCRef, std::set<std::chrono::year_month>> wallet_months_differ;
  std::set<std::pair<CategoryUse, std::chrono::year_month>>
      category_months_differ;
};

[[nodiscard]] OneCRegisters ReplayRegisters(const OneCBackup& backup);

// What the check reads: MyMoney's balances and report sums.
struct CheckRepositories {
  core::CurrencyRepository* currencies;
  core::AccountRepository* accounts;
  core::OperationRepository* operations;
};

// Compares every account's balance at every month end from `first` to
// `last`, and the report's sums per category, currency and month, with
// `registers`. The import's own categories (opening balance, debt written
// off, debt credited) are left out - 1C kept those amounts out of Затраты -
// and so are the months a reduced income changes. A difference is
// kRuleViolation listing the first differences, each with the account or
// category and the month.
[[nodiscard]] core::Status CheckRegisters(
    const OneCRegisters& registers, const CataloguePlan& plan,
    const ImportedCatalogues& imported, const CheckRepositories& repositories);

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_REGISTER_CHECK_H_

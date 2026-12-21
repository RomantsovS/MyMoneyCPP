#include "importer/register_check.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/account.h"
#include "core/amount_text.h"
#include "core/category.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/repositories/operation_repository.h"
#include "core/strong_id.h"
#include "importer/catalogue_import.h"
#include "importer/catalogue_plan.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {
namespace {

using std::chrono::year_month;

year_month MonthOf(std::chrono::year_month_day date) {
  return {date.year(), date.month()};
}

std::string MonthText(year_month month) {
  return std::format("{:04}-{:02}", static_cast<int>(month.year()),
                     static_cast<unsigned>(month.month()));
}

std::chrono::year_month_day LastDay(year_month month) {
  return std::chrono::year_month_day_last(
      month.year(), std::chrono::month_day_last(month.month()));
}

// The Долги entry of a joint Расход: what the person owes you more (+) or
// less (-). Like 1C: a Расход entry of СуммаДолг when the rest of the joint
// amount covers it, else a Приход entry.
std::int64_t JointDebt(const OneCOperation& operation) {
  const std::int64_t debt = operation.debt_amount.hundredths;
  return operation.joint_amount.hundredths - operation.amount.hundredths >= debt
             ? -debt
             : debt;
}

// The Затраты entry of a joint Расход: minus your share.
std::int64_t JointExpense(const OneCOperation& operation) {
  const std::int64_t paid = operation.amount.hundredths;
  const std::int64_t debt = operation.debt_amount.hundredths;
  return paid == 0 ? -debt : debt - paid;
}

class Replay {
 public:
  explicit Replay(const OneCBackup& backup) : backup_(&backup) {
    for (const OneCCategory& category : backup.categories) {
      categories_.emplace(category.ref, &category);
    }
    for (const OneCOperation& operation : backup.operations) {
      operations_.emplace(operation.ref, &operation);
    }
  }

  OneCRegisters Run() {
    for (const OneCOpeningBalance& opening : backup_->opening_balances) {
      if (opening.posted && !opening.deleted) {
        const year_month month = MonthOf(opening.date.date);
        See(month);
        Add(registers_.wallets[opening.wallet], month,
            opening.amount.hundredths);
      }
    }
    for (const OneCOperation& operation : backup_->operations) {
      if (operation.posted && !operation.deleted) {
        See(MonthOf(operation.date.date));
        Post(operation);
      }
    }
    return std::move(registers_);
  }

 private:
  static void Add(MonthlyTurnovers& turnovers, year_month month,
                  std::int64_t hundredths) {
    if (hundredths != 0) {
      turnovers[month] += hundredths;
    }
  }

  void See(year_month month) {
    if (!seen_any_ || month < registers_.first) {
      registers_.first = month;
    }
    if (!seen_any_ || registers_.last < month) {
      registers_.last = month;
    }
    seen_any_ = true;
  }

  void Wallet(const OneCRef& wallet, year_month month,
              std::int64_t hundredths) {
    if (!wallet.empty()) {
      Add(registers_.wallets[wallet], month, hundredths);
    }
  }

  void Debt(const OneCOperation& operation, year_month month,
            std::int64_t hundredths) {
    if (hundredths != 0) {
      Add(registers_.debts[{operation.person, operation.currency}], month,
          hundredths);
    }
  }

  [[nodiscard]] std::optional<CategoryUse> Use(
      const OneCOperation& operation, const OneCOperation* basis) const {
    if (operation.category.empty()) {
      return std::nullopt;
    }
    const std::optional<core::CategoryKind> kind =
        CategoryKindOf(operation, basis, categories_);
    if (!kind.has_value()) {
      return std::nullopt;
    }
    return CategoryUse{operation.category, *kind};
  }

  void Expense(const OneCOperation& operation, const OneCOperation* basis,
               year_month month, std::int64_t hundredths) {
    if (const std::optional<CategoryUse> use = Use(operation, basis);
        use.has_value() && hundredths != 0) {
      Add(registers_.expenses[{*use, operation.currency}], month, hundredths);
    }
  }

  void Post(const OneCOperation& operation) {
    const year_month month = MonthOf(operation.date.date);
    const std::int64_t sum = operation.amount.hundredths;
    switch (operation.type) {
      case OneCOperationType::kExpense:
        Wallet(operation.wallet, month, -sum);
        if (operation.joint) {
          Debt(operation, month, JointDebt(operation));
          Expense(operation, nullptr, month, JointExpense(operation));
        } else {
          Expense(operation, nullptr, month, -sum);
        }
        return;
      case OneCOperationType::kIncome:
        Wallet(operation.wallet, month, sum);
        Expense(operation, nullptr, month, sum);
        return;
      case OneCOperationType::kTransfer:
        Wallet(operation.wallet, month, -sum);
        Wallet(operation.receiver_wallet, month,
               operation.receiver_amount.hundredths);
        return;
      case OneCOperationType::kDebt:
        PostDebt(operation, month, sum);
        return;
      case OneCOperationType::kReversal:
        PostReversal(operation, month, sum);
        return;
    }
  }

  void PostDebt(const OneCOperation& operation, year_month month,
                std::int64_t sum) {
    switch (operation.debt_type) {
      case OneCDebtType::kDebit:
        Wallet(operation.wallet, month, -sum);
        Debt(operation, month, sum);
        return;
      case OneCDebtType::kCredit:
        Wallet(operation.wallet, month, sum);
        Debt(operation, month, -sum);
        return;
      case OneCDebtType::kWriteOff:
        Debt(operation, month, -sum);
        Expense(operation, nullptr, month, -sum);
        return;
      case OneCDebtType::kAccrual:
        Debt(operation, month, sum);
        Expense(operation, nullptr, month, sum);
        return;
      case OneCDebtType::kOffset:  // + on Метка, - on МеткаОтправитель
      case OneCDebtType::kNone:
        return;
    }
  }

  void PostReversal(const OneCOperation& operation, year_month month,
                    std::int64_t sum) {
    const auto found = operations_.find(operation.basis);
    if (found == operations_.end()) {
      return;
    }
    const OneCOperation& basis = *found->second;
    if (basis.type == OneCOperationType::kIncome) {
      Wallet(operation.wallet, month, -sum);
      Expense(operation, &basis, month, -sum);
      NoteReduction(operation, basis, month);
    } else if (basis.type == OneCOperationType::kExpense) {
      Wallet(operation.wallet, month, sum);
      if (operation.joint) {
        Debt(operation, month, -JointDebt(operation));
        Expense(operation, &basis, month, -JointExpense(operation));
      } else {
        Expense(operation, &basis, month, sum);
      }
    }
  }

  // The import reduces the income itself, on its own date.
  void NoteReduction(const OneCOperation& reversal, const OneCOperation& income,
                     year_month month) {
    const year_month income_month = MonthOf(income.date.date);
    for (year_month differs = income_month; differs < month;
         differs += std::chrono::months(1)) {
      registers_.wallet_months_differ[income.wallet].insert(differs);
    }
    if (const std::optional<CategoryUse> use = Use(income, nullptr)) {
      registers_.category_months_differ.emplace(*use, income_month);
    }
    if (const std::optional<CategoryUse> use = Use(reversal, &income)) {
      registers_.category_months_differ.emplace(*use, month);
    }
  }

  const OneCBackup* backup_;
  std::map<OneCRef, const OneCCategory*> categories_;
  std::map<OneCRef, const OneCOperation*> operations_;
  OneCRegisters registers_;
  bool seen_any_ = false;
};

// The differences found; the message lists the first ones.
class Differences {
 public:
  void Add(std::string difference) {
    ++count_;
    if (listed_.size() < kListed) {
      listed_.push_back(std::move(difference));
    }
  }

  [[nodiscard]] core::Status Result() const {
    if (count_ == 0) {
      return {};
    }
    std::string message = std::format(
        "the import does not match the old app's registers ({} {}):", count_,
        count_ == 1 ? "difference" : "differences");
    for (const std::string& difference : listed_) {
      message += "\n- " + difference;
    }
    if (count_ > listed_.size()) {
      message += std::format("\n- ... and {} more", count_ - listed_.size());
    }
    return core::MakeError(core::ErrorCode::kRuleViolation, message);
  }

 private:
  static constexpr std::size_t kListed = 20;
  std::vector<std::string> listed_;
  std::size_t count_ = 0;
};

// An account to check: its balance at every month end.
struct AccountCheck {
  std::string name;
  std::optional<core::AccountId> id;  // nullopt: MyMoney has no such account
  core::CurrencyCode currency;
  const MonthlyTurnovers* expected = nullptr;
  const std::set<year_month>* months_differ = nullptr;
};

class Checker {
 public:
  Checker(const OneCRegisters& registers, const CataloguePlan& plan,
          const ImportedCatalogues& imported,
          const CheckRepositories& repositories)
      : registers_(&registers),
        plan_(&plan),
        imported_(&imported),
        repositories_(&repositories) {}

  core::Status Run() {
    if (!registers_->first.ok()) {
      return {};  // no documents
    }
    core::Result<std::vector<AccountCheck>> accounts = Accounts();
    if (!accounts) {
      return std::unexpected(std::move(accounts).error());
    }
    for (const AccountCheck& account : *accounts) {
      if (core::Status status = CheckAccount(account); !status) {
        return status;
      }
    }
    if (core::Status status = CheckCategories(); !status) {
      return status;
    }
    return differences_.Result();
  }

 private:
  [[nodiscard]] core::Result<int> Digits(core::CurrencyCode currency) {
    if (const auto found = digits_.find(currency); found != digits_.end()) {
      return found->second;
    }
    return repositories_->currencies->Get(currency).transform(
        [&](const core::Currency& stored) {
          digits_.emplace(currency, stored.minor_digits());
          return stored.minor_digits();
        });
  }

  // Debt accounts have no name (ADR-0023).
  [[nodiscard]] static std::string DebtName(std::string_view person,
                                            core::CurrencyCode currency) {
    return std::format("debts of {} ({})", person, currency.code());
  }

  [[nodiscard]] std::string PersonName(const OneCRef& person) const {
    for (const PlannedNamedItem& item : plan_->people) {
      if (item.ref == person) {
        return item.name;
      }
    }
    return person;
  }

  [[nodiscard]] static std::string Amount(std::int64_t minor,
                                          core::CurrencyCode currency,
                                          int digits) {
    return std::format("{} {}", core::FormatAmount(minor, digits),
                       currency.code());
  }

  // The imported wallets and every debt account, each with its expected
  // turnovers.
  [[nodiscard]] core::Result<std::vector<AccountCheck>> Accounts() {
    std::vector<AccountCheck> accounts = Wallets();
    core::Result<std::vector<core::Account>> debt_accounts =
        repositories_->accounts->ListDebtAccounts();
    if (!debt_accounts) {
      return std::unexpected(std::move(debt_accounts).error());
    }
    AddDebts(*debt_accounts, accounts);
    return accounts;
  }

  [[nodiscard]] std::vector<AccountCheck> Wallets() {
    std::vector<AccountCheck> accounts;
    for (const auto& [wallet, account] : imported_->accounts) {
      const auto expected = registers_->wallets.find(wallet);
      const auto differ = registers_->wallet_months_differ.find(wallet);
      accounts.push_back({
          .name = account.name,
          .id = account.id,
          .currency = account.currency,
          .expected = expected == registers_->wallets.end() ? nullptr
                                                            : &expected->second,
          .months_differ = differ == registers_->wallet_months_differ.end()
                               ? nullptr
                               : &differ->second,
      });
    }
    for (const auto& [wallet, turnovers] : registers_->wallets) {
      if (!imported_->accounts.contains(wallet)) {
        differences_.Add(
            std::format("the old app's wallet {} has no account", wallet));
      }
    }
    return accounts;
  }

  // The debts of each person and currency, and the debt accounts the old
  // app has no debts for (they must stay at zero).
  void AddDebts(const std::vector<core::Account>& debt_accounts,
                std::vector<AccountCheck>& accounts) {
    std::set<core::AccountId> expected_debts;
    for (const auto& [key, turnovers] : registers_->debts) {
      const auto& [person, currency_ref] = key;
      const auto person_id = imported_->people.find(person);
      const auto currency = plan_->currencies.find(currency_ref);
      if (person_id == imported_->people.end() ||
          currency == plan_->currencies.end()) {
        differences_.Add(std::format(
            "the old app's debts of {} in currency {} have no account",
            PersonName(person), currency_ref));
        continue;
      }
      AccountCheck check{
          .name = DebtName(PersonName(person), currency->second),
          .id = std::nullopt,
          .currency = currency->second,
          .expected = &turnovers,
          .months_differ = nullptr,
      };
      if (const auto found = std::ranges::find_if(
              debt_accounts,
              [&](const core::Account& account) {
                return account.person_id == person_id->second &&
                       account.currency == currency->second;
              });
          found != debt_accounts.end()) {
        check.id = found->id;
        expected_debts.insert(found->id);
      }
      accounts.push_back(std::move(check));
    }
    for (const core::Account& account : debt_accounts) {
      if (!expected_debts.contains(account.id)) {
        accounts.push_back({
            .name = DebtName(PersonNameOf(account), account.currency),
            .id = account.id,
            .currency = account.currency,
            .expected = nullptr,
            .months_differ = nullptr,
        });
      }
    }
  }

  [[nodiscard]] std::string PersonNameOf(const core::Account& account) const {
    for (const auto& [ref, id] : imported_->people) {
      if (account.person_id == id) {
        return PersonName(ref);
      }
    }
    return "?";
  }

  core::Status CheckAccount(const AccountCheck& account) {
    const core::Result<int> digits = Digits(account.currency);
    if (!digits) {
      return std::unexpected(digits.error());
    }
    std::int64_t expected = 0;
    for (year_month month = registers_->first; month <= registers_->last;
         month += std::chrono::months(1)) {
      if (account.expected != nullptr) {
        if (const auto turnover = account.expected->find(month);
            turnover != account.expected->end()) {
          expected += turnover->second;
        }
      }
      if (account.months_differ != nullptr &&
          account.months_differ->contains(month)) {
        continue;
      }
      std::int64_t actual = 0;
      if (account.id.has_value()) {
        const core::Result<std::int64_t> sum =
            repositories_->operations->SumMovements(*account.id,
                                                    LastDay(month));
        if (!sum) {
          return std::unexpected(sum.error());
        }
        actual = *sum;
      }
      const std::optional<std::int64_t> expected_minor =
          ToMinorUnits({.hundredths = expected}, *digits);
      if (expected_minor != actual) {
        differences_.Add(std::format(
            "account '{}' at the end of {}: the old app {}, MyMoney {}",
            account.name, MonthText(month),
            Amount(expected_minor.value_or(0), account.currency, *digits),
            Amount(actual, account.currency, *digits)));
        return {};  // later months would only repeat it
      }
    }
    return {};
  }

  // A report row: a category and a currency.
  using CategoryKey = std::pair<core::CategoryId, core::CurrencyCode>;

  core::Status CheckCategories() {
    PrepareCategories();
    for (year_month month = registers_->first; month <= registers_->last;
         month += std::chrono::months(1)) {
      if (core::Status status = CheckCategoryMonth(month); !status) {
        return status;
      }
    }
    return {};
  }

  // The replayed Затраты mapped to MyMoney's categories (merged categories
  // add up), and what the comparison leaves out.
  void PrepareCategories() {
    for (std::size_t i = 0; i < imported_->categories.size(); ++i) {
      category_names_.emplace(imported_->categories.at(i),
                              plan_->categories.at(i).name);
    }
    left_out_ = {
        imported_->categories.at(plan_->opening_balance),
        imported_->categories.at(plan_->debt_written_off),
        imported_->categories.at(plan_->debt_credited),
    };
    for (const auto& [key, turnovers] : registers_->expenses) {
      const std::optional<CategoryKey> mapped = Map(key.first, key.second);
      if (!mapped.has_value()) {
        differences_.Add(std::format(
            "the old app's category {} in currency {} has no category",
            key.first.first, key.second));
        continue;
      }
      MonthlyTurnovers& into = expected_categories_[*mapped];
      for (const auto& [month, hundredths] : turnovers) {
        into[month] += hundredths;
      }
    }
    for (const auto& [use, month] : registers_->category_months_differ) {
      if (const auto index = plan_->category_of.find(use);
          index != plan_->category_of.end()) {
        category_months_differ_.emplace(imported_->categories.at(index->second),
                                        month);
      }
    }
  }

  [[nodiscard]] std::optional<CategoryKey> Map(const CategoryUse& use,
                                               const OneCRef& currency) const {
    const auto index = plan_->category_of.find(use);
    const auto code = plan_->currencies.find(currency);
    if (index == plan_->category_of.end() || code == plan_->currencies.end()) {
      return std::nullopt;
    }
    return CategoryKey{imported_->categories.at(index->second), code->second};
  }

  // Every report row of the month against the replayed Затраты.
  core::Status CheckCategoryMonth(year_month month) {
    const core::Result<std::vector<core::CategorySum>> sums =
        repositories_->operations->SumByCategory({
            .from = std::chrono::year_month_day(month / 1),
            .to = LastDay(month),
        });
    if (!sums) {
      return std::unexpected(sums.error());
    }
    // (expected hundredths, actual minor units)
    std::map<CategoryKey, std::pair<std::int64_t, std::int64_t>> rows;
    for (const auto& [key, turnovers] : expected_categories_) {
      if (const auto turnover = turnovers.find(month);
          turnover != turnovers.end()) {
        rows[key].first += turnover->second;
      }
    }
    for (const core::CategorySum& sum : *sums) {
      rows[{sum.category_id, sum.currency}].second += sum.minor_units;
    }
    for (const auto& [key, sides] : rows) {
      if (left_out_.contains(key.first) ||
          category_months_differ_.contains({key.first, month})) {
        continue;
      }
      if (core::Status status =
              CompareCategory(key, month, sides.first, sides.second);
          !status) {
        return status;
      }
    }
    return {};
  }

  core::Status CompareCategory(const CategoryKey& key, year_month month,
                               std::int64_t expected_hundredths,
                               std::int64_t actual) {
    const auto& [category, currency] = key;
    const core::Result<int> digits = Digits(currency);
    if (!digits) {
      return std::unexpected(digits.error());
    }
    const std::optional<std::int64_t> expected =
        ToMinorUnits({.hundredths = expected_hundredths}, *digits);
    if (expected != actual) {
      const auto name = category_names_.find(category);
      differences_.Add(std::format(
          "category '{}' in {}: the old app {}, MyMoney {}",
          name == category_names_.end() ? std::string("?") : name->second,
          MonthText(month), Amount(expected.value_or(0), currency, *digits),
          Amount(actual, currency, *digits)));
    }
    return {};
  }

  const OneCRegisters* registers_;
  const CataloguePlan* plan_;
  const ImportedCatalogues* imported_;
  const CheckRepositories* repositories_;
  std::map<core::CurrencyCode, int> digits_;
  std::map<core::CategoryId, std::string> category_names_;
  std::set<core::CategoryId> left_out_;
  std::map<CategoryKey, MonthlyTurnovers> expected_categories_;
  std::set<std::pair<core::CategoryId, year_month>> category_months_differ_;
  Differences differences_;
};

}  // namespace

OneCRegisters ReplayRegisters(const OneCBackup& backup) {
  return Replay(backup).Run();
}

core::Status CheckRegisters(const OneCRegisters& registers,
                            const CataloguePlan& plan,
                            const ImportedCatalogues& imported,
                            const CheckRepositories& repositories) {
  return Checker(registers, plan, imported, repositories).Run();
}

}  // namespace mymoney::importer

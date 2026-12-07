#include "core/services/balance_service.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <vector>

#include "core/account.h"
#include "core/check.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {
namespace {

// A change of one account's balance from a day on.
struct Shift {
  AccountId account_id;
  std::chrono::year_month_day date;
  std::int64_t minor_units;
};

// The shifts of adding (sign 1) or removing (sign -1) an operation.
void AddShifts(const OperationDraft& draft, int sign,
               std::vector<Shift>& shifts) {
  for (const Movement& movement : draft.movements()) {
    shifts.push_back({
        .account_id = movement.account_id,
        .date = draft.date(),
        .minor_units = sign * movement.amount.minor_units(),
    });
  }
}

// How much one account's balance changes from each changed day on (until
// the next one), in date order.
struct Step {
  std::chrono::year_month_day date;
  std::int64_t total_shift;
};

std::vector<Step> Steps(AccountId account_id,
                        const std::vector<Shift>& shifts) {
  std::map<std::chrono::year_month_day, std::int64_t> by_date;
  for (const Shift& shift : shifts) {
    if (shift.account_id == account_id) {
      by_date[shift.date] += shift.minor_units;
    }
  }
  std::vector<Step> steps;
  steps.reserve(by_date.size());
  std::int64_t total = 0;
  for (const auto& [date, minor_units] : by_date) {
    total += minor_units;
    steps.push_back({.date = date, .total_shift = total});
  }
  return steps;
}

// A warning if the shifts take the account below zero on some day.
Result<std::optional<BalanceWarning>> CheckAccount(
    AccountRepository& accounts, OperationRepository& operations,
    AccountId account_id, const std::vector<Shift>& shifts) {
  const std::vector<Step> steps = Steps(account_id, shifts);
  if (std::ranges::none_of(
          steps, [](const Step& step) { return step.total_shift < 0; })) {
    return std::nullopt;  // the change lowers no day
  }
  const Result<Account> account = accounts.Get(account_id);
  if (!account.has_value()) {
    return std::unexpected(account.error());
  }
  if (account->allow_negative) {
    return std::nullopt;
  }
  // Between two changed days the stored balances move by the same amount.
  std::optional<LowestBalance> lowest;
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const std::optional<std::chrono::year_month_day> before =
        i + 1 < steps.size() ? std::optional(steps.at(i + 1).date)
                             : std::nullopt;
    Result<LowestBalance> found =
        operations.FindLowestBalance(account_id, steps.at(i).date, before);
    if (!found.has_value()) {
      return std::unexpected(found.error());
    }
    found->minor_units += steps.at(i).total_shift;
    if (!lowest.has_value() || found->minor_units < lowest->minor_units) {
      lowest = *found;
    }
  }
  if (!lowest.has_value() || lowest->minor_units >= 0) {
    return std::nullopt;
  }
  return BalanceWarning{
      .account = *account,
      .lowest = Money(lowest->minor_units, account->currency),
      .date = lowest->date,
  };
}

// The warnings of all accounts the shifts touch, in the order they first
// appear.
Result<std::vector<BalanceWarning>> CheckShifts(
    AccountRepository& accounts, OperationRepository& operations,
    const std::vector<Shift>& shifts) {
  std::vector<AccountId> account_ids;
  for (const Shift& shift : shifts) {
    if (!std::ranges::contains(account_ids, shift.account_id)) {
      account_ids.push_back(shift.account_id);
    }
  }
  std::vector<BalanceWarning> warnings;
  for (const AccountId account_id : account_ids) {
    const Result<std::optional<BalanceWarning>> warning =
        CheckAccount(accounts, operations, account_id, shifts);
    if (!warning.has_value()) {
      return std::unexpected(warning.error());
    }
    if (warning->has_value()) {
      warnings.push_back(**warning);
    }
  }
  return warnings;
}

}  // namespace

BalanceService::BalanceService(AccountRepository* accounts,
                               OperationRepository* operations)
    : accounts_(accounts), operations_(operations) {
  Check(accounts_ != nullptr, "BalanceService needs an AccountRepository");
  Check(operations_ != nullptr, "BalanceService needs an OperationRepository");
}

Result<Money> BalanceService::GetBalance(
    AccountId account_id, std::optional<std::chrono::year_month_day> on) {
  return accounts_->Get(account_id).and_then([&](const Account& account) {
    return operations_->SumMovements(account_id, on)
        .transform(
            [&](std::int64_t sum) { return Money(sum, account.currency); });
  });
}

Result<std::vector<BalanceWarning>> BalanceService::CheckDraft(
    const OperationDraft& draft, std::optional<OperationId> replaced) {
  // The new version first: the warnings follow its accounts' order.
  std::vector<Shift> shifts;
  AddShifts(draft, 1, shifts);
  if (replaced.has_value()) {
    const Result<Operation> stored = operations_->Get(*replaced);
    if (!stored.has_value()) {
      return std::unexpected(stored.error());
    }
    AddShifts(stored->draft, -1, shifts);
  }
  return CheckShifts(*accounts_, *operations_, shifts);
}

Result<std::vector<BalanceWarning>> BalanceService::CheckDelete(
    OperationId id) {
  return operations_->Get(id).and_then([&](const Operation& stored) {
    std::vector<Shift> shifts;
    AddShifts(stored.draft, -1, shifts);
    return CheckShifts(*accounts_, *operations_, shifts);
  });
}

}  // namespace mymoney::core

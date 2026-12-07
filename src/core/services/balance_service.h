#ifndef MYMONEY_CORE_SERVICES_BALANCE_SERVICE_H_
#define MYMONEY_CORE_SERVICES_BALANCE_SERVICE_H_

#include <chrono>
#include <optional>
#include <vector>

#include "core/account.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

// An account that a change would take below zero (ADR-0021).
//
// cppcoreguidelines-pro-type-member-init reports `lowest` as uninitialized: a
// false positive, as for Operation - Money has no default constructor, so
// neither has BalanceWarning.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct BalanceWarning {
  Account account;
  // The lowest end-of-day balance with the change, and the first day it is
  // reached.
  Money lowest;
  std::chrono::year_month_day date;

  friend bool operator==(const BalanceWarning&,
                         const BalanceWarning&) = default;
};

// Account balances in the account's own currency (conversion into another
// currency: ConversionService), and the check that warns before a change
// takes an account below zero.
class BalanceService {
 public:
  // The repositories are not owned and must outlive the service.
  BalanceService(AccountRepository* accounts, OperationRepository* operations);

  // The balance at the end of day `on`, or the current balance if nullopt.
  [[nodiscard]] Result<Money> GetBalance(
      AccountId account_id,
      std::optional<std::chrono::year_month_day> on = std::nullopt);

  // The accounts that `draft` would take below zero (ADR-0021), posted as a
  // new operation or replacing the stored operation `replaced`; empty if
  // none. Only an account whose balance the change lowers on some day is
  // checked, unless it may go below zero (Account::allow_negative); then
  // every end-of-day balance from the earliest changed day on counts, with
  // the change applied. A warning is advice: posting is not refused.
  // kNotFound for an unknown operation, or an unknown account to check.
  [[nodiscard]] Result<std::vector<BalanceWarning>> CheckDraft(
      const OperationDraft& draft,
      std::optional<OperationId> replaced = std::nullopt);

  // The same for deleting the stored operation `id`.
  [[nodiscard]] Result<std::vector<BalanceWarning>> CheckDelete(OperationId id);

 private:
  AccountRepository* accounts_;
  OperationRepository* operations_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_BALANCE_SERVICE_H_

#include "core/operation.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/check.h"
#include "core/error.h"
#include "core/money.h"
#include "core/strong_id.h"

namespace mymoney::core {
namespace {

Status ValidateDate(std::chrono::year_month_day date) {
  if (!date.ok()) {
    return MakeError(ErrorCode::kInvalidArgument, "invalid date");
  }
  return {};
}

// `what` names the amount in the error message, e.g. "amount out".
Status ValidateAmount(const Money& amount, std::string_view what) {
  if (!amount.IsPositive()) {
    return MakeError(ErrorCode::kInvalidArgument,
                     std::format("{} must be positive, got {} minor units",
                                 what, amount.minor_units()));
  }
  if (amount.minor_units() > Money::kMaxInputMinorUnits) {
    return MakeError(
        ErrorCode::kInvalidArgument,
        std::format("{} is too large: {} minor units, max {}", what,
                    amount.minor_units(), Money::kMaxInputMinorUnits));
  }
  return {};
}

Status ValidateTransferAccounts(AccountId from_account_id,
                                AccountId to_account_id) {
  if (from_account_id == to_account_id) {
    return MakeError(ErrorCode::kRuleViolation,
                     "a transfer needs two different accounts");
  }
  return {};
}

// The shape of a joint expense's shares (ADR-0023); `amount` is the total.
Status ValidateShares(AccountId payer_id, const Money& amount,
                      const std::vector<Share>& shares) {
  std::int64_t total = 0;
  for (auto it = shares.begin(); it != shares.end(); ++it) {
    if (Status valid = ValidateAmount(it->amount, "a share"); !valid) {
      return valid;
    }
    if (it->amount.currency() != amount.currency()) {
      return MakeError(
          ErrorCode::kRuleViolation,
          std::format("a share is in {}, the expense in {}",
                      it->amount.currency().code(), amount.currency().code()));
    }
    if (it->account_id == payer_id) {
      return MakeError(ErrorCode::kRuleViolation,
                       "a share cannot go to the account that pays");
    }
    if (std::any_of(shares.begin(), it, [&](const Share& earlier) {
          return earlier.account_id == it->account_id;
        })) {
      return MakeError(ErrorCode::kRuleViolation,
                       "each share needs a different account");
    }
    // No overflow: every share is at most Money::kMaxInputMinorUnits, far
    // below the int64 range for any number of people at a table.
    total += it->amount.minor_units();
  }
  if (total > amount.minor_units()) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("the shares add up to {} minor units, more "
                                 "than the expense ({})",
                                 total, amount.minor_units()));
  }
  return {};
}

Status ValidateTransferAmounts(const Money& amount_out,
                               const Money& amount_in) {
  if (amount_out.currency() == amount_in.currency() &&
      amount_out != amount_in) {
    return MakeError(ErrorCode::kRuleViolation,
                     "a transfer in one currency must move equal amounts; "
                     "record a fee as a separate expense");
  }
  return {};
}

}  // namespace

Result<OperationDraft> OperationDraft::Expense(std::chrono::year_month_day date,
                                               AccountId account_id,
                                               CategoryId category_id,
                                               Money amount,
                                               std::string comment,
                                               std::vector<Share> shares) {
  return ValidateDate(date)
      .and_then([&] { return ValidateAmount(amount, "amount"); })
      .and_then([&] { return ValidateShares(account_id, amount, shares); })
      .transform([&] {
        std::vector<Movement> movements{
            {
                .account_id = account_id,
                .category_id = category_id,
                .amount = -amount,
            },
        };
        for (const Share& share : shares) {
          movements.push_back({
              .account_id = share.account_id,
              .category_id = category_id,
              .amount = share.amount,
          });
        }
        return OperationDraft(date, OperationType::kExpense, std::move(comment),
                              std::move(movements), std::nullopt);
      });
}

Money EqualShare(const Money& total, int others) {
  Check(others >= 1, "EqualShare needs at least one other person");
  return {total.minor_units() / (others + 1), total.currency()};
}

void OperationDraft::SetLabels(std::vector<LabelId> labels) {
  std::ranges::sort(labels);
  const auto duplicates = std::ranges::unique(labels);
  labels.erase(duplicates.begin(), duplicates.end());
  labels_ = std::move(labels);
}

std::vector<Share> OperationDraft::shares() const {
  std::vector<Share> result;
  if (has_shares()) {
    for (const Movement& movement : movements_ | std::views::drop(1)) {
      result.push_back(
          {.account_id = movement.account_id, .amount = movement.amount});
    }
  }
  return result;
}

Result<OperationDraft> OperationDraft::Income(std::chrono::year_month_day date,
                                              AccountId account_id,
                                              CategoryId category_id,
                                              Money amount,
                                              std::string comment) {
  return SingleMovement(OperationType::kIncome, date, account_id, category_id,
                        amount, std::move(comment), std::nullopt);
}

Result<OperationDraft> OperationDraft::Refund(
    std::chrono::year_month_day date, AccountId account_id,
    CategoryId category_id, Money amount, std::string comment,
    std::optional<OperationId> refund_of) {
  return SingleMovement(OperationType::kRefund, date, account_id, category_id,
                        amount, std::move(comment), refund_of);
}

// Each step runs only if the previous one succeeded; the first error is
// returned unchanged (std::expected's monadic operations, C++23).
Result<OperationDraft> OperationDraft::SingleMovement(
    OperationType type, std::chrono::year_month_day date, AccountId account_id,
    CategoryId category_id, Money amount, std::string comment,
    std::optional<OperationId> refund_of) {
  return ValidateDate(date)
      .and_then([&] { return ValidateAmount(amount, "amount"); })
      .transform([&] {
        // An income and a refund bring money in.
        std::vector<Movement> movements{
            {
                .account_id = account_id,
                .category_id = category_id,
                .amount = amount,
            },
        };
        return OperationDraft(date, type, std::move(comment),
                              std::move(movements), refund_of);
      });
}

Result<OperationDraft> OperationDraft::Transfer(
    std::chrono::year_month_day date, AccountId from_account_id,
    Money amount_out, AccountId to_account_id, Money amount_in,
    std::string comment) {
  return ValidateDate(date)
      .and_then([&] { return ValidateAmount(amount_out, "amount out"); })
      .and_then([&] { return ValidateAmount(amount_in, "amount in"); })
      .and_then([&] {
        return ValidateTransferAccounts(from_account_id, to_account_id);
      })
      .and_then([&] { return ValidateTransferAmounts(amount_out, amount_in); })
      .transform([&] {
        std::vector<Movement> movements{
            {.account_id = from_account_id,
             .category_id = std::nullopt,
             .amount = -amount_out},
            {.account_id = to_account_id,
             .category_id = std::nullopt,
             .amount = amount_in},
        };
        return OperationDraft(date, OperationType::kTransfer,
                              std::move(comment), std::move(movements),
                              std::nullopt);
      });
}

}  // namespace mymoney::core

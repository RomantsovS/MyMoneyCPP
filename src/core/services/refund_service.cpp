#include "core/services/refund_service.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

#include "core/check.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/repositories/operation_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

RefundService::RefundService(OperationRepository* operations)
    : operations_(operations) {
  Check(operations_ != nullptr, "RefundService needs an OperationRepository");
}

Result<std::optional<RefundWarning>> RefundService::CheckDraft(
    const OperationDraft& draft, std::optional<OperationId> replaced) {
  // The expense as it would be, and what the draft itself adds to its
  // refunds.
  std::optional<Operation> expense;
  std::int64_t added = 0;
  const std::optional<OperationId> refund_of = draft.refund_of();
  if (draft.type() == OperationType::kRefund && refund_of.has_value()) {
    Result<Operation> stored = operations_->Get(*refund_of);
    if (!stored) {
      return std::unexpected(std::move(stored).error());
    }
    if (stored->draft.type() != OperationType::kExpense) {
      return std::nullopt;  // refused by OperationService anyway
    }
    expense = std::move(*stored);
    added = draft.movements().front().amount.minor_units();
  } else if (draft.type() == OperationType::kExpense && replaced.has_value()) {
    expense = Operation{.id = *replaced, .draft = draft};
  } else {
    return std::nullopt;
  }

  const Result<std::vector<RefundedTotal>> totals =
      operations_->SumRefunds({expense->id});
  if (!totals) {
    return std::unexpected(totals.error());
  }
  std::int64_t refunded = totals->empty() ? 0 : totals->front().minor_units;

  // A refund being edited is counted in the totals already: count it once,
  // with its new amount.
  if (replaced.has_value() && *replaced != expense->id) {
    const Result<Operation> old = operations_->Get(*replaced);
    if (!old) {
      return std::unexpected(old.error());
    }
    if (old->draft.refund_of() == expense->id) {
      refunded -= old->draft.movements().front().amount.minor_units();
    }
  }
  refunded += added;

  const Money spent = -expense->draft.movements().front().amount;
  if (refunded <= spent.minor_units()) {
    return std::nullopt;
  }
  return RefundWarning{
      .expense = std::move(*expense),
      .refunded = Money(refunded, spent.currency()),
  };
}

}  // namespace mymoney::core

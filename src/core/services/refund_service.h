#ifndef MYMONEY_CORE_SERVICES_REFUND_SERVICE_H_
#define MYMONEY_CORE_SERVICES_REFUND_SERVICE_H_

#include <optional>

#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/repositories/operation_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

// An expense whose refunds a change would make larger than the expense
// itself (ADR-0022).
//
// cppcoreguidelines-pro-type-member-init: a false positive, as for
// BalanceWarning - Operation and Money have no default constructor.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct RefundWarning {
  Operation expense;  // as it would be with the change
  Money refunded;     // all its refunds with the change, a positive amount

  friend bool operator==(const RefundWarning&, const RefundWarning&) = default;
};

// The over-refund check (ADR-0022). The rules a refund must follow are
// checked by OperationService; this is advice, like BalanceService's check.
class RefundService {
 public:
  // The repository is not owned and must outlive the service.
  explicit RefundService(OperationRepository* operations);

  // A warning if `draft`, posted as a new operation or replacing the stored
  // operation `replaced`, would make the refunds of an expense add up to more
  // than the expense: a linked refund, or an expense edited to a smaller
  // amount. nullopt otherwise. kNotFound for an unknown operation.
  [[nodiscard]] Result<std::optional<RefundWarning>> CheckDraft(
      const OperationDraft& draft,
      std::optional<OperationId> replaced = std::nullopt);

 private:
  OperationRepository* operations_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_REFUND_SERVICE_H_

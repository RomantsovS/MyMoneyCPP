#ifndef MYMONEY_CORE_SERVICES_OPERATION_SERVICE_H_
#define MYMONEY_CORE_SERVICES_OPERATION_SERVICE_H_

#include "core/error.h"
#include "core/operation.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

// Posts operations: checks the rules that need stored data, then stores the
// operation with its movements in one step (ADR-0006, ADR-0012).
class OperationService {
 public:
  // The repositories are not owned and must outlive the service.
  OperationService(AccountRepository* accounts, CategoryRepository* categories,
                   OperationRepository* operations);

  // For every movement: the account exists, is not archived and has the
  // movement's currency; the category exists, is not a group (ADR-0015) and
  // matches the operation type (income, or expense for an expense or a
  // refund). A linked refund (ADR-0022): its original exists and is an
  // expense, and the refund has its currency and category and is dated on or
  // after it. Nothing is stored if any check fails.
  [[nodiscard]] Result<Operation> Post(const OperationDraft& draft);

  // Makes operation `id` the given draft (ADR-0019). The new draft follows
  // the rules of Post(); in addition every account of the operation as it is
  // stored must be active - an archived account freezes its history. An
  // expense that has refunds stays an expense in their currency, dated on or
  // before the earliest of them; its refunds follow its category, unless one
  // is on an archived account (ADR-0022).
  [[nodiscard]] Result<Operation> Update(OperationId id,
                                         const OperationDraft& draft);

  // Removes the operation; all of its accounts must be active (ADR-0019),
  // and an expense must have no refunds (ADR-0022).
  [[nodiscard]] Status Delete(OperationId id);

 private:
  [[nodiscard]] Status CheckMovement(const Movement& movement,
                                     OperationType type);
  // kRuleViolation if one of the operation's accounts is archived.
  [[nodiscard]] Status CheckAccountsActive(const OperationDraft& stored);
  // The rules of a refund for its original expense, if it has one.
  [[nodiscard]] Status CheckRefundLink(const OperationDraft& draft);
  // The rules for changing expense `id` to `draft` while it has refunds.
  [[nodiscard]] Status CheckRefundedExpense(OperationId id,
                                            const OperationDraft& draft);
  // kRuleViolation if operation `id` has refunds.
  [[nodiscard]] Status CheckNoRefunds(OperationId id);

  AccountRepository* accounts_;
  CategoryRepository* categories_;
  OperationRepository* operations_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_OPERATION_SERVICE_H_

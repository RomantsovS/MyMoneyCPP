#ifndef MYMONEY_CORE_SERVICES_OPERATION_SERVICE_H_
#define MYMONEY_CORE_SERVICES_OPERATION_SERVICE_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/account.h"
#include "core/error.h"
#include "core/operation.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

// Posts operations: checks the rules that need stored data, then stores the
// operation with its movements in one step (ADR-0006, ADR-0012).
class OperationService {
 public:
  // The repositories are not owned and must outlive the service.
  OperationService(AccountRepository* accounts, CategoryRepository* categories,
                   OperationRepository* operations, PersonRepository* persons,
                   LabelRepository* labels);

  // For every movement: the account exists, is not archived and has the
  // movement's currency; the category exists, is not a group (ADR-0015) and
  // matches the operation type (income, or expense for an expense or a
  // refund). A linked refund (ADR-0022): its original exists and is an
  // expense, and the refund has its currency and category and is dated on or
  // after it. People's debt accounts (ADR-0023 and its 2026-12-21
  // amendment) appear in transfers, as the shares of an expense, as the payer
  // of an expense without shares and as the account of an income; a refund
  // and the payer of a joint expense are your own accounts. A joint expense
  // cannot be refunded with a link. Every label exists and is not archived
  // (ADR-0024), except that a linked refund may have its expense's labels.
  // Nothing is stored if any check fails.
  [[nodiscard]] Result<Operation> Post(const OperationDraft& draft);

  // Makes operation `id` the given draft (ADR-0019). The new draft follows
  // the rules of Post(); in addition every account of the operation as it is
  // stored must be active - an archived account freezes its history. An
  // expense that has refunds stays an expense in their currency, dated on or
  // before the earliest of them; its refunds follow its category, unless one
  // is on an archived account (ADR-0022); it cannot get shares. A label the
  // stored operation has may stay on it when archived (ADR-0024).
  [[nodiscard]] Result<Operation> Update(OperationId id,
                                         const OperationDraft& draft);

  // Removes the operation; all of its accounts must be active (ADR-0019),
  // and an expense must have no refunds (ADR-0022).
  [[nodiscard]] Status Delete(OperationId id);

 private:
  // CheckMovement() for every movement of `draft`.
  [[nodiscard]] Status CheckMovements(const OperationDraft& draft);
  // `index` is the movement's position in the draft: an expense's first
  // movement is the payer, the others are its shares (ADR-0023); `shared`:
  // the draft is an expense with shares.
  [[nodiscard]] Status CheckMovement(const Movement& movement,
                                     OperationType type, std::size_t index,
                                     bool shared);
  // "account 'Card'", or "Anna's account in EUR" for a debt account.
  [[nodiscard]] std::string Describe(const Account& account);
  // kRuleViolation if one of the operation's accounts is archived.
  [[nodiscard]] Status CheckAccountsActive(const OperationDraft& stored);
  // The rules of a refund for its original expense, if it has one.
  [[nodiscard]] Status CheckRefundLink(const OperationDraft& draft);
  // The rules for changing expense `id` to `draft` while it has refunds.
  [[nodiscard]] Status CheckRefundedExpense(OperationId id,
                                            const OperationDraft& draft);
  // kRuleViolation if operation `id` has refunds.
  [[nodiscard]] Status CheckNoRefunds(OperationId id);
  // Every label of `draft` exists; one that is archived must be one of
  // `stored` (the stored operation's labels) or, for a linked refund, of its
  // expense's labels (ADR-0024 amendment).
  [[nodiscard]] Status CheckLabels(const OperationDraft& draft,
                                   std::vector<LabelId> stored);

  AccountRepository* accounts_;
  CategoryRepository* categories_;
  OperationRepository* operations_;
  PersonRepository* persons_;
  LabelRepository* labels_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_OPERATION_SERVICE_H_

#include "core/services/operation_service.h"

#include <expected>
#include <format>
#include <optional>
#include <utility>
#include <vector>

#include "core/account.h"
#include "core/category.h"
#include "core/check.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/operation.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {
namespace {

// The category kind an operation of this type needs: a refund reduces an
// expense (ADR-0022).
CategoryKind RequiredCategoryKind(OperationType type) {
  return type == OperationType::kIncome ? CategoryKind::kIncome
                                        : CategoryKind::kExpense;
}

}  // namespace

OperationService::OperationService(AccountRepository* accounts,
                                   CategoryRepository* categories,
                                   OperationRepository* operations)
    : accounts_(accounts), categories_(categories), operations_(operations) {
  Check(accounts_ != nullptr, "OperationService needs an AccountRepository");
  Check(categories_ != nullptr, "OperationService needs a CategoryRepository");
  Check(operations_ != nullptr,
        "OperationService needs an OperationRepository");
}

Result<Operation> OperationService::Post(const OperationDraft& draft) {
  for (const Movement& movement : draft.movements()) {
    if (Status status = CheckMovement(movement, draft.type()); !status) {
      return std::unexpected(std::move(status).error());
    }
  }
  if (Status status = CheckRefundLink(draft); !status) {
    return std::unexpected(std::move(status).error());
  }
  return operations_->Add(draft);
}

Result<Operation> OperationService::Update(OperationId id,
                                           const OperationDraft& draft) {
  const Result<Operation> stored = operations_->Get(id);
  if (!stored) {
    return std::unexpected(stored.error());
  }
  if (Status status = CheckAccountsActive(stored->draft); !status) {
    return std::unexpected(std::move(status).error());
  }
  for (const Movement& movement : draft.movements()) {
    if (Status status = CheckMovement(movement, draft.type()); !status) {
      return std::unexpected(std::move(status).error());
    }
  }
  if (Status status = CheckRefundLink(draft).and_then(
          [&] { return CheckRefundedExpense(id, draft); });
      !status) {
    return std::unexpected(std::move(status).error());
  }
  return operations_->Replace(id, draft);
}

Status OperationService::Delete(OperationId id) {
  return operations_->Get(id)
      .and_then([&](const Operation& stored) {
        return CheckAccountsActive(stored.draft);
      })
      .and_then([&] { return CheckNoRefunds(id); })
      .and_then([&] { return operations_->Delete(id); });
}

Status OperationService::CheckRefundLink(const OperationDraft& draft) {
  const std::optional<OperationId> original_id = draft.refund_of();
  if (!original_id.has_value()) {
    return {};
  }
  const Result<Operation> original = operations_->Get(*original_id);
  if (!original) {
    return std::unexpected(original.error());
  }
  if (original->draft.type() != OperationType::kExpense) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("operation {} is not an expense; only "
                                 "expenses can be refunded",
                                 original_id->value()));
  }
  // Both have exactly one movement (ADR-0006, ADR-0022).
  const Movement& spent = original->draft.movements().front();
  const Movement& back = draft.movements().front();
  if (back.amount.currency() != spent.amount.currency()) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("the expense is in {0}: its refund goes to "
                                 "an account in {0} too",
                                 spent.amount.currency().code()));
  }
  if (back.category_id != spent.category_id) {
    return MakeError(ErrorCode::kRuleViolation,
                     "a refund has the category of its expense");
  }
  if (draft.date() < original->draft.date()) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("a refund cannot be dated before its "
                                 "expense ({})",
                                 FormatDate(original->draft.date())));
  }
  return {};
}

Status OperationService::CheckRefundedExpense(OperationId id,
                                              const OperationDraft& draft) {
  const Result<std::vector<Operation>> refunds =
      operations_->List({.refund_of = id});
  if (!refunds) {
    return std::unexpected(refunds.error());
  }
  if (refunds->empty()) {
    return {};
  }
  if (draft.type() != OperationType::kExpense) {
    return MakeError(ErrorCode::kRuleViolation,
                     "this expense has refunds; it stays an expense");
  }
  const Movement& spent = draft.movements().front();
  // Oldest first: the first refund dated before the expense is the earliest.
  for (const Operation& refund : *refunds) {
    const Movement& back = refund.draft.movements().front();
    if (back.amount.currency() != spent.amount.currency()) {
      return MakeError(ErrorCode::kRuleViolation,
                       std::format("this expense has refunds in {0}; its "
                                   "account stays in {0}",
                                   back.amount.currency().code()));
    }
    if (refund.draft.date() < draft.date()) {
      return MakeError(ErrorCode::kRuleViolation,
                       std::format("this expense has a refund on {}; it "
                                   "cannot be dated later",
                                   FormatDate(refund.draft.date())));
    }
    if (back.category_id != spent.category_id) {
      // The refund's category follows; an archived account freezes it.
      const Result<Account> account = accounts_->Get(back.account_id);
      if (!account) {
        return std::unexpected(account.error());
      }
      if (account->archived) {
        return MakeError(ErrorCode::kRuleViolation,
                         std::format("a refund of this expense is on the "
                                     "archived account '{}'; its category "
                                     "cannot change",
                                     account->name));
      }
    }
  }
  return {};
}

Status OperationService::CheckNoRefunds(OperationId id) {
  const Result<std::vector<Operation>> refunds =
      operations_->List({.refund_of = id, .limit = 1});
  if (!refunds) {
    return std::unexpected(refunds.error());
  }
  if (!refunds->empty()) {
    return MakeError(ErrorCode::kRuleViolation,
                     "this expense has refunds; delete them first");
  }
  return {};
}

Status OperationService::CheckAccountsActive(const OperationDraft& stored) {
  for (const Movement& movement : stored.movements()) {
    const Result<Account> account = accounts_->Get(movement.account_id);
    if (!account) {
      return std::unexpected(account.error());
    }
    if (account->archived) {
      return MakeError(ErrorCode::kRuleViolation,
                       std::format("account '{}' is archived: unarchive it to "
                                   "change its operations",
                                   account->name));
    }
  }
  return {};
}

Status OperationService::CheckMovement(const Movement& movement,
                                       OperationType type) {
  const Result<Account> account = accounts_->Get(movement.account_id);
  if (!account) {
    return std::unexpected(account.error());
  }
  if (account->archived) {
    return MakeError(
        ErrorCode::kRuleViolation,
        std::format("account '{}' is archived and gets no new operations",
                    account->name));
  }
  if (account->currency != movement.amount.currency()) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("account '{}' is in {}, the amount is in {}",
                                 account->name, account->currency.code(),
                                 movement.amount.currency().code()));
  }

  if (!movement.category_id.has_value()) {
    return {};  // transfers have no category
  }
  const Result<Category> category = categories_->Get(*movement.category_id);
  if (!category) {
    return std::unexpected(category.error());
  }
  if (category->is_group) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("'{}' is a group; operations need one of "
                                 "its categories",
                                 category->name));
  }
  if (category->kind != RequiredCategoryKind(type)) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("category '{}' has the wrong kind for this "
                                 "operation (expense vs. income)",
                                 category->name));
  }
  return {};
}

}  // namespace mymoney::core

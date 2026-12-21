#include "core/services/operation_service.h"

#include <cstddef>
#include <expected>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "core/account.h"
#include "core/category.h"
#include "core/check.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/label.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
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
                                   OperationRepository* operations,
                                   PersonRepository* persons,
                                   LabelRepository* labels)
    : accounts_(accounts),
      categories_(categories),
      operations_(operations),
      persons_(persons),
      labels_(labels) {
  Check(accounts_ != nullptr, "OperationService needs an AccountRepository");
  Check(categories_ != nullptr, "OperationService needs a CategoryRepository");
  Check(operations_ != nullptr,
        "OperationService needs an OperationRepository");
  Check(persons_ != nullptr, "OperationService needs a PersonRepository");
  Check(labels_ != nullptr, "OperationService needs a LabelRepository");
}

Result<Operation> OperationService::Post(const OperationDraft& draft) {
  if (Status status = CheckMovements(draft); !status) {
    return std::unexpected(std::move(status).error());
  }
  if (Status status = CheckRefundLink(draft).and_then(
          [&] { return CheckLabels(draft, {}); });
      !status) {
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
  if (Status status = CheckMovements(draft); !status) {
    return std::unexpected(std::move(status).error());
  }
  if (Status status =
          CheckRefundLink(draft)
              .and_then([&] { return CheckRefundedExpense(id, draft); })
              .and_then(
                  [&] { return CheckLabels(draft, stored->draft.labels()); });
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
  if (original->draft.has_shares()) {
    return MakeError(ErrorCode::kRuleViolation,
                     "a joint expense cannot be refunded with a link yet; "
                     "refund your share without a link and settle the debts "
                     "with transfers");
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
  if (draft.has_shares()) {
    return MakeError(ErrorCode::kRuleViolation,
                     "this expense has refunds; it cannot be shared");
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

Status OperationService::CheckLabels(const OperationDraft& draft,
                                     std::vector<LabelId> stored) {
  std::vector<LabelId> kept = std::move(stored);
  // A refund belongs to its expense's occasion even after that label was
  // archived.
  if (const std::optional<OperationId> expense = draft.refund_of();
      expense.has_value()) {
    const Result<Operation> original = operations_->Get(*expense);
    if (!original) {
      return std::unexpected(original.error());
    }
    kept.insert(kept.end(), original->draft.labels().begin(),
                original->draft.labels().end());
  }
  for (const LabelId id : draft.labels()) {
    const Result<Label> label = labels_->Get(id);
    if (!label) {
      return std::unexpected(label.error());
    }
    if (label->archived && !std::ranges::contains(kept, id)) {
      return MakeError(
          ErrorCode::kRuleViolation,
          std::format("label '{}' is archived; restore it to use it again",
                      label->name));
    }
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
                       std::format("{} is archived: unarchive it to change "
                                   "its operations",
                                   Describe(*account)));
    }
  }
  return {};
}

Status OperationService::CheckMovements(const OperationDraft& draft) {
  std::size_t index = 0;
  for (const Movement& movement : draft.movements()) {
    if (Status status =
            CheckMovement(movement, draft.type(), index, draft.has_shares());
        !status) {
      return status;
    }
    ++index;
  }
  return {};
}

std::string OperationService::Describe(const Account& account) {
  if (!account.person_id.has_value()) {
    return std::format("account '{}'", account.name);
  }
  const Result<Person> person = persons_->Get(*account.person_id);
  return std::format("{}'s account in {}",
                     person ? person->name : std::string("a person"),
                     account.currency.code());
}

Status OperationService::CheckMovement(const Movement& movement,
                                       OperationType type, std::size_t index,
                                       bool shared) {
  const Result<Account> account = accounts_->Get(movement.account_id);
  if (!account) {
    return std::unexpected(account.error());
  }
  if (account->archived) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("{} is archived and gets no new operations",
                                 Describe(*account)));
  }
  if (account->currency != movement.amount.currency()) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("{} is in {}, the amount is in {}",
                                 Describe(*account), account->currency.code(),
                                 movement.amount.currency().code()));
  }
  // People's debt accounts (ADR-0023 and its 2026-12-21 amendment): in
  // transfers, as the shares of an expense, paying an expense for you and
  // receiving an income - never a refund, nor paying a joint expense.
  const bool share = type == OperationType::kExpense && index > 0;
  if (share && !account->is_debt()) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("a share goes to a person's account, not to "
                                 "{}",
                                 Describe(*account)));
  }
  if (account->is_debt() && type == OperationType::kRefund) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("a refund goes to one of your own accounts, "
                                 "not to {}",
                                 Describe(*account)));
  }
  if (account->is_debt() && shared && !share) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("a joint expense is paid from one of your "
                                 "own accounts, not from {}",
                                 Describe(*account)));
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

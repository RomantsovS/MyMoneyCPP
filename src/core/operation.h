#ifndef MYMONEY_CORE_OPERATION_H_
#define MYMONEY_CORE_OPERATION_H_

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/error.h"
#include "core/money.h"
#include "core/strong_id.h"

namespace mymoney::core {

enum class OperationType : std::uint8_t {
  kExpense,
  kIncome,
  kTransfer,
  kRefund,  // money back for an expense (ADR-0022)
};

// One signed change of one account's balance (ADR-0006): positive - money
// comes in, negative - money goes out. The amount is in the currency of the
// account.
struct Movement {
  AccountId account_id;
  std::optional<CategoryId> category_id;  // nullopt for transfers
  Money amount;

  friend bool operator==(const Movement&, const Movement&) = default;
};

// A person's part of a joint expense (ADR-0023): it goes to their debt
// account, which then shows that they owe it to you.
struct Share {
  AccountId account_id;  // a person's debt account
  Money amount;          // positive, in the expense's currency

  friend bool operator==(const Share&, const Share&) = default;
};

// "Split equally" (ADR-0023): `total` divided between you and `others`
// people (at least one). Each of them gets the returned amount, rounded down
// to the minor unit; the remainder is your share.
[[nodiscard]] Money EqualShare(const Money& total, int others);

// A well-formed operation that is not stored yet (ADR-0012).
//
// It can only be created by the factory functions below, which enforce the
// shape rules of ADR-0006, ADR-0022 and ADR-0023. Rules that need other data
// (does the account exist, does its currency match) are checked by
// OperationService.
class OperationDraft {
 public:
  // Money spent from an account: a negative movement of the positive
  // `amount` with an expense category. A joint expense (ADR-0023) has
  // `shares` too: a positive movement for each, with the same category, so
  // the category sums to your own share. The shares are in the expense's
  // currency, on different accounts other than the paying one, and add up to
  // at most the amount. The payer's movement always comes first.
  [[nodiscard]] static Result<OperationDraft> Expense(
      std::chrono::year_month_day date, AccountId account_id,
      CategoryId category_id, Money amount, std::string comment,
      std::vector<Share> shares = {});

  // Money received on an account: one positive movement with an income
  // category.
  [[nodiscard]] static Result<OperationDraft> Income(
      std::chrono::year_month_day date, AccountId account_id,
      CategoryId category_id, Money amount, std::string comment);

  // Money moved between two accounts: a negative movement on the source and a
  // positive one on the target, without categories. In the same currency both
  // amounts must be equal (a fee is a separate expense); between currencies
  // they are independent - the exchange rate of this particular transfer.
  [[nodiscard]] static Result<OperationDraft> Transfer(
      std::chrono::year_month_day date, AccountId from_account_id,
      Money amount_out, AccountId to_account_id, Money amount_in,
      std::string comment);

  // Money back for an expense (ADR-0022): one positive movement with an
  // expense category, so it reduces that expense on its own date. `refund_of`
  // is the original expense, or nullopt for a refund without one (cashback,
  // an expense older than the data). The rules that need the original are
  // checked by OperationService.
  [[nodiscard]] static Result<OperationDraft> Refund(
      std::chrono::year_month_day date, AccountId account_id,
      CategoryId category_id, Money amount, std::string comment,
      std::optional<OperationId> refund_of);

  [[nodiscard]] std::chrono::year_month_day date() const { return date_; }
  [[nodiscard]] OperationType type() const { return type_; }
  [[nodiscard]] const std::string& comment() const { return comment_; }
  [[nodiscard]] const std::vector<Movement>& movements() const {
    return movements_;
  }
  // The shares of a joint expense (ADR-0023), in order; empty for every
  // other operation.
  [[nodiscard]] std::vector<Share> shares() const;
  [[nodiscard]] bool has_shares() const {
    return type_ == OperationType::kExpense && movements_.size() > 1;
  }

  // The expense this refund belongs to; nullopt for every other type.
  [[nodiscard]] std::optional<OperationId> refund_of() const {
    return refund_of_;
  }

  // The operation's labels (ADR-0024), sorted by id, each once. Any type may
  // have labels; they do not change the shape. Whether they exist and are
  // not archived is checked by OperationService.
  [[nodiscard]] const std::vector<LabelId>& labels() const { return labels_; }
  // Replaces the labels; sorts them and drops duplicates.
  void SetLabels(std::vector<LabelId> labels);

  friend bool operator==(const OperationDraft&,
                         const OperationDraft&) = default;

 private:
  // Shared by Income and Refund: one movement with a category.
  static Result<OperationDraft> SingleMovement(
      OperationType type, std::chrono::year_month_day date,
      AccountId account_id, CategoryId category_id, Money amount,
      std::string comment, std::optional<OperationId> refund_of);

  OperationDraft(std::chrono::year_month_day date, OperationType type,
                 std::string comment, std::vector<Movement> movements,
                 std::optional<OperationId> refund_of)
      : date_(date),
        type_(type),
        comment_(std::move(comment)),
        movements_(std::move(movements)),
        refund_of_(refund_of) {}

  std::chrono::year_month_day date_;
  OperationType type_;
  std::string comment_;
  std::vector<Movement> movements_;
  std::optional<OperationId> refund_of_;
  std::vector<LabelId> labels_;  // sorted, unique
};

// A stored operation: a draft plus the id the storage assigned.
//
// cppcoreguidelines-pro-type-member-init reports `id` as uninitialized - a
// false positive: Operation has no default constructor (OperationId and
// OperationDraft have none), so `id` is always set. The check reports it only
// in translation units that never use Operation's implicit constructors.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct Operation {
  OperationId id;
  OperationDraft draft;

  friend bool operator==(const Operation&, const Operation&) = default;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_OPERATION_H_

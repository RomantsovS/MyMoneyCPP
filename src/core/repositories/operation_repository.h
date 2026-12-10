#ifndef MYMONEY_CORE_REPOSITORIES_OPERATION_REPOSITORY_H_
#define MYMONEY_CORE_REPOSITORIES_OPERATION_REPOSITORY_H_

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/operation.h"
#include "core/strong_id.h"

namespace mymoney::core {

// The order of List() results: by date, then by id (the order of entry).
enum class OperationOrder : std::uint8_t {
  kOldestFirst,  // the CLI's journal
  kNewestFirst,  // the app's journal (ADR-0019)
};

// Which operations List() returns; every part is optional (ADR-0014,
// ADR-0019) and all given parts must match.
struct OperationFilter {
  // Every part has a default, so a designated initializer may name only the
  // parts it needs: List({.category_id = id}).
  std::optional<std::chrono::year_month_day> from = std::nullopt;  // on/after
  std::optional<std::chrono::year_month_day> to = std::nullopt;    // on/before
  std::optional<AccountId> account_id = std::nullopt;  // moves money here
  // Moves money on any of this person's debt accounts (ADR-0023).
  std::optional<PersonId> person_id = std::nullopt;
  // With this category - or, for a group, with any of its categories.
  std::optional<CategoryId> category_id = std::nullopt;
  // Whose comment contains this text. Like SQLite's LIKE: case is ignored
  // for Latin letters only; every character matches itself.
  std::optional<std::string> comment_contains = std::nullopt;
  // The refunds of this expense (ADR-0022).
  std::optional<OperationId> refund_of = std::nullopt;
  // That have this label (ADR-0024).
  std::optional<LabelId> label_id = std::nullopt;
  OperationOrder order = OperationOrder::kOldestFirst;
  std::optional<int> limit = std::nullopt;  // at most this many, in `order`
};

// The lowest end-of-day balance of an account in a range of days
// (ADR-0021), in minor units of its currency.
struct LowestBalance {
  std::chrono::year_month_day date;  // the first day it is reached
  std::int64_t minor_units;

  friend bool operator==(const LowestBalance&, const LowestBalance&) = default;
};

// The refunds of one expense added up (ADR-0022), in minor units of its
// currency (a refund has the currency of its expense).
struct RefundedTotal {
  OperationId expense_id;
  std::int64_t minor_units;

  friend bool operator==(const RefundedTotal&, const RefundedTotal&) = default;
};

// The movements of one category in one currency added up (ADR-0025), in
// minor units of that currency: a row of the income/expense report.
struct CategorySum {
  CategoryId category_id;
  CurrencyCode currency;
  std::int64_t minor_units;

  friend bool operator==(const CategorySum&, const CategorySum&) = default;
};

// Storage of operations and their movements. Implemented with SQLite in M2.
// Validation is the job of OperationService; a repository only stores.
class OperationRepository {
 public:
  virtual ~OperationRepository() = default;

  // Stores the operation together with all its movements - all or nothing -
  // and returns it with its new id. Like the database's foreign key, a
  // refund's `refund_of` must be a stored operation (kStorage otherwise).
  [[nodiscard]] virtual Result<Operation> Add(const OperationDraft& draft) = 0;
  // kNotFound if there is no operation with this id.
  [[nodiscard]] virtual Result<Operation> Get(OperationId id) = 0;

  // The operations matching `filter`, in `filter.order`.
  [[nodiscard]] virtual Result<std::vector<Operation>> List(
      const OperationFilter& filter) = 0;

  // Makes operation `id` the given draft - its date, type, comment, link and
  // all movements - in one transaction: all or nothing (ADR-0019). If the
  // draft is an expense, its refunds get its category in the same
  // transaction (ADR-0022). Returns it with the same id; kNotFound if there is
  // no operation with this id.
  [[nodiscard]] virtual Result<Operation> Replace(
      OperationId id, const OperationDraft& draft) = 0;
  // Removes the operation with its movements; kNotFound if there is none.
  // An expense that has refunds is refused, like by the database's foreign
  // key (kStorage).
  [[nodiscard]] virtual Status Delete(OperationId id) = 0;

  // The most recently entered operation of this type - the highest id, not
  // the latest date - so a form can start with its accounts (ADR-0017).
  // kNotFound if there is none.
  [[nodiscard]] virtual Result<Operation> Latest(OperationType type) = 0;

  // The categories of the most recently entered operations of this type,
  // newest first, each one once, at most `limit` (ADR-0017). Empty for
  // transfers, which have no category. Precondition: limit >= 0.
  [[nodiscard]] virtual Result<std::vector<CategoryId>> RecentCategories(
      OperationType type, int limit) = 0;

  // The labels of the most recently entered operations, newest first (for
  // one operation in id order), each once, at most `limit`; archived labels
  // are left out (ADR-0024). Precondition: limit >= 0.
  [[nodiscard]] virtual Result<std::vector<LabelId>> RecentLabels(
      int limit) = 0;

  // The sum of all movement amounts of an account, in minor units of the
  // account's currency, for operations dated on or before `up_to` (all
  // operations if nullopt). In M2 this is one SQL SUM, so balances never need
  // to load the movements themselves.
  [[nodiscard]] virtual Result<std::int64_t> SumMovements(
      AccountId account_id,
      std::optional<std::chrono::year_month_day> up_to) = 0;

  // The lowest end-of-day balance of an account on the days from `from` up
  // to, but not including, `before` (to the end of its history if nullopt).
  // The balance at the end of `from` always counts; after it only days with
  // movements can be lower. There is no order within a day. Of equal
  // balances the earliest day is returned. In SQL a running sum (window
  // function), so the movements are never loaded.
  // Precondition: before > from.
  [[nodiscard]] virtual Result<LowestBalance> FindLowestBalance(
      AccountId account_id, std::chrono::year_month_day from,
      std::optional<std::chrono::year_month_day> before) = 0;

  // The refunded total of each of these expenses that has refunds, ordered
  // by expense id; expenses without refunds are left out. One query for a
  // whole journal page (ADR-0022).
  [[nodiscard]] virtual Result<std::vector<RefundedTotal>> SumRefunds(
      const std::vector<OperationId>& expense_ids) = 0;

  // For the operations matching `filter` - the same ones List() returns -
  // the sums of their movements that have a category, one row per category
  // and currency (the currency of the movement's account), ordered by
  // category id, then currency code. `filter.order` and `filter.limit` do
  // not apply. The signs are the movements': an expense is negative, a
  // refund or an income positive, and a joint expense sums to minus your
  // share (ADR-0025). One SQL GROUP BY; the movements are never loaded.
  [[nodiscard]] virtual Result<std::vector<CategorySum>> SumByCategory(
      const OperationFilter& filter) = 0;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_REPOSITORIES_OPERATION_REPOSITORY_H_

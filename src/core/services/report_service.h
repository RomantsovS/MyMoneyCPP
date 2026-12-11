#ifndef MYMONEY_CORE_SERVICES_REPORT_SERVICE_H_
#define MYMONEY_CORE_SERVICES_REPORT_SERVICE_H_

#include <vector>

#include "core/category.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/operation_repository.h"

namespace mymoney::core {

// The income/expense report (ADR-0025). Amounts are shown positive in both
// sections: money spent under Expenses, money earned under Income. An
// expense category with more refunds than spending in the period is
// negative.
//
// cppcoreguidelines-pro-type-member-init reports the Money members as
// uninitialized: a false positive, as for BalanceWarning - Money has no
// default constructor, so neither have these structs.

// A category's sum.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct CategoryAmount {
  Category category;
  Money amount;

  friend bool operator==(const CategoryAmount&,
                         const CategoryAmount&) = default;
};

// A top-level row: a group with its categories, or a category without a
// group. Not recursive: groups hold only categories (ADR-0015).
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct ReportRow {
  Category category;
  // A category's sum; a group's is the sum of its categories.
  Money amount;
  // A group's categories with a sum; empty for a category.
  std::vector<CategoryAmount> categories;

  friend bool operator==(const ReportRow&, const ReportRow&) = default;
};

// Expenses or Income: the rows with a sum, largest first (then by name) at
// each level, and their total.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct ReportSection {
  Money total;
  std::vector<ReportRow> rows;

  friend bool operator==(const ReportSection&, const ReportSection&) = default;
};

// The report of one currency; amounts are never converted (ADR-0004).
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct CurrencyReport {
  CurrencyCode currency;
  ReportSection expenses;
  ReportSection income;
  Money net;  // income - expenses

  friend bool operator==(const CurrencyReport&,
                         const CurrencyReport&) = default;
};

// Builds the income/expense report from the sums of the operations that a
// filter picks (OperationRepository::SumByCategory).
class ReportService {
 public:
  // The repositories are not owned and must outlive the service.
  ReportService(CategoryRepository* categories,
                OperationRepository* operations);

  // One report per currency that has sums, ordered by currency code; empty
  // if no operation with a category matches. A category whose operations
  // add up to zero is still shown: it had money in the period. `order` and
  // `limit` of the filter do not apply. kNotFound if a sum's category (or
  // its group) is not stored.
  [[nodiscard]] Result<std::vector<CurrencyReport>> Build(
      const OperationFilter& filter);

 private:
  CategoryRepository* categories_;
  OperationRepository* operations_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_REPORT_SERVICE_H_

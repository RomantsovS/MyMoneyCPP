#include "core/services/report_service.h"

#include <algorithm>
#include <expected>
#include <format>
#include <map>
#include <span>
#include <utility>
#include <vector>

#include "core/category.h"
#include "core/check.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {
namespace {

using CategoryMap = std::map<CategoryId, Category>;

Result<Category> Find(const CategoryMap& categories, CategoryId id) {
  const auto it = categories.find(id);
  if (it == categories.end()) {
    return MakeError(ErrorCode::kNotFound,
                     std::format("no category with id {}", id.value()));
  }
  return it->second;
}

// Largest amount first, then by name.
template <typename Row>
void SortLargestFirst(std::vector<Row>& rows) {
  std::ranges::sort(rows, [](const Row& a, const Row& b) {
    if (a.amount != b.amount) {
      return a.amount.minor_units() > b.amount.minor_units();
    }
    return a.category.name < b.category.name;
  });
}

// The section of the categories of `kind` among `sums`, all in `currency`.
Result<ReportSection> BuildSection(std::span<const CategorySum> sums,
                                   CategoryKind kind,
                                   const CategoryMap& categories,
                                   CurrencyCode currency) {
  ReportSection section{.total = Money::Zero(currency), .rows = {}};
  std::map<CategoryId, ReportRow> groups;
  for (const CategorySum& sum : sums) {
    const Result<Category> category = Find(categories, sum.category_id);
    if (!category) {
      return std::unexpected(category.error());
    }
    if (category->kind != kind) {
      continue;
    }
    // Shown positive: an expense's movements are negative.
    const Money stored(sum.minor_units, currency);
    const Money amount = kind == CategoryKind::kExpense ? -stored : stored;
    section.total += amount;
    if (!category->parent_id.has_value()) {
      section.rows.push_back(
          {.category = *category, .amount = amount, .categories = {}});
      continue;
    }
    const Result<Category> group = Find(categories, *category->parent_id);
    if (!group) {
      return std::unexpected(group.error());
    }
    ReportRow& entry =
        groups
            .try_emplace(group->id, ReportRow{.category = *group,
                                              .amount = Money::Zero(currency),
                                              .categories = {}})
            .first->second;
    entry.amount += amount;
    entry.categories.push_back({.category = *category, .amount = amount});
  }
  for (auto& [id, group] : groups) {
    section.rows.push_back(std::move(group));
  }
  SortLargestFirst(section.rows);
  for (ReportRow& row : section.rows) {
    SortLargestFirst(row.categories);
  }
  return section;
}

}  // namespace

ReportService::ReportService(CategoryRepository* categories,
                             OperationRepository* operations)
    : categories_(categories), operations_(operations) {
  Check(categories_ != nullptr && operations_ != nullptr,
        "ReportService needs its repositories");
}

Result<std::vector<CurrencyReport>> ReportService::Build(
    const OperationFilter& filter) {
  const Result<std::vector<CategorySum>> sums =
      operations_->SumByCategory(filter);
  if (!sums) {
    return std::unexpected(sums.error());
  }
  const Result<std::vector<Category>> stored = categories_->List();
  if (!stored) {
    return std::unexpected(stored.error());
  }
  CategoryMap categories;
  for (const Category& category : *stored) {
    categories.emplace(category.id, category);
  }
  // The sums of each currency, ordered by currency code.
  std::map<CurrencyCode, std::vector<CategorySum>> by_currency;
  for (const CategorySum& sum : *sums) {
    by_currency[sum.currency].push_back(sum);
  }

  std::vector<CurrencyReport> reports;
  for (const auto& [currency, currency_sums] : by_currency) {
    Result<ReportSection> expenses = BuildSection(
        currency_sums, CategoryKind::kExpense, categories, currency);
    if (!expenses) {
      return std::unexpected(std::move(expenses).error());
    }
    Result<ReportSection> income = BuildSection(
        currency_sums, CategoryKind::kIncome, categories, currency);
    if (!income) {
      return std::unexpected(std::move(income).error());
    }
    const Money net = income->total - expenses->total;
    reports.push_back({
        .currency = currency,
        .expenses = std::move(*expenses),
        .income = std::move(*income),
        .net = net,
    });
  }
  return reports;
}

}  // namespace mymoney::core

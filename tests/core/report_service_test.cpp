#include "core/services/report_service.h"

#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/repositories/operation_repository.h"
#include "core/services_test_base.h"
#include "core/strong_id.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

// A top-level row as the report shows it; `categories` for a group.
ReportRow Row(const Category& category, Money amount,
              std::vector<CategoryAmount> categories = {}) {
  return {
      .category = category,
      .amount = amount,
      .categories = std::move(categories),
  };
}

// A group's category.
CategoryAmount Line(const Category& category, Money amount) {
  return {.category = category, .amount = amount};
}

class ReportServiceTest : public ServicesTestBase {
 protected:
  // Posts `draft`, labelled with `labels`.
  void Post(const Result<OperationDraft>& draft,
            std::vector<LabelId> labels = {}) {
    OperationDraft labelled = draft.value();
    labelled.SetLabels(std::move(labels));
    const Result<Operation> posted = operation_service_.Post(labelled);
    ASSERT_TRUE(posted.has_value()) << posted.error().message;
  }

  // December 2026.
  std::vector<CurrencyReport> December(OperationFilter filter = {}) {
    filter.from = Date(2026, 12, 1);
    filter.to = Date(2026, 12, 31);
    return report_service_.Build(filter).value();
  }

  Account card_ = AddAccount("Card");
  Account cash_ = AddAccount("Cash");
  Account dollars_ = AddAccount("Dollars", kUsd);
  Category food_ = AddGroup("Food", CategoryKind::kExpense);
  Category groceries_ =
      AddCategory("Groceries", CategoryKind::kExpense, food_.id);
  Category restaurants_ =
      AddCategory("Restaurants", CategoryKind::kExpense, food_.id);
  Category transport_ = AddCategory("Transport", CategoryKind::kExpense);
  Category salary_ = AddCategory("Salary", CategoryKind::kIncome);
  ReportService report_service_{&categories_, &operations_};
};

TEST_F(ReportServiceTest, NothingWithoutOperations) {
  EXPECT_EQ(December(), std::vector<CurrencyReport>{});
}

// Groups with their categories, categories without a group, totals and the
// net; amounts positive in both sections; transfers do not count.
TEST_F(ReportServiceTest, BuildsTheTreeWithTotals) {
  Post(OperationDraft::Expense(Date(2026, 12, 1), card_.id, groceries_.id,
                               Eur(3000), ""));
  Post(OperationDraft::Expense(Date(2026, 12, 2), cash_.id, groceries_.id,
                               Eur(2500), ""));
  Post(OperationDraft::Expense(Date(2026, 12, 3), card_.id, restaurants_.id,
                               Eur(4000), ""));
  Post(OperationDraft::Expense(Date(2026, 12, 4), card_.id, transport_.id,
                               Eur(4000), ""));
  Post(OperationDraft::Income(Date(2026, 12, 5), card_.id, salary_.id,
                              Eur(200000), ""));
  Post(OperationDraft::Transfer(Date(2026, 12, 6), card_.id, Eur(10000),
                                cash_.id, Eur(10000), ""));
  // Another month.
  Post(OperationDraft::Expense(Date(2026, 11, 30), card_.id, transport_.id,
                               Eur(700), ""));

  EXPECT_EQ(
      December(),
      (std::vector<CurrencyReport>{{
          .currency = kEur,
          .expenses = {.total = Eur(13500),
                       .rows =
                           {
                               Row(food_, Eur(9500),
                                   {
                                       Line(groceries_, Eur(5500)),
                                       Line(restaurants_, Eur(4000)),
                                   }),
                               Row(transport_, Eur(4000)),
                           }},
          .income = {.total = Eur(200000), .rows = {Row(salary_, Eur(200000))}},
          .net = Eur(186500),
      }}));
}

// At each level the largest amount first; equal amounts by name.
TEST_F(ReportServiceTest, OrdersByAmountThenByName) {
  const Category books = AddCategory("Books", CategoryKind::kExpense);
  Post(OperationDraft::Expense(Date(2026, 12, 1), card_.id, transport_.id,
                               Eur(500), ""));
  Post(OperationDraft::Expense(Date(2026, 12, 2), card_.id, books.id, Eur(500),
                               ""));
  Post(OperationDraft::Expense(Date(2026, 12, 3), card_.id, restaurants_.id,
                               Eur(300), ""));
  Post(OperationDraft::Expense(Date(2026, 12, 4), card_.id, groceries_.id,
                               Eur(100), ""));

  EXPECT_EQ(December().front().expenses.rows,
            (std::vector<ReportRow>{
                Row(books, Eur(500)),
                Row(transport_, Eur(500)),
                Row(food_, Eur(400),
                    {
                        Line(restaurants_, Eur(300)),
                        Line(groceries_, Eur(100)),
                    }),
            }));
}

// One report per currency, by code, never converted; a currency with only
// income has an empty Expenses section.
TEST_F(ReportServiceTest, ReportsEachCurrencyApart) {
  Post(OperationDraft::Expense(Date(2026, 12, 1), dollars_.id, transport_.id,
                               Usd(1200), ""));
  Post(OperationDraft::Income(Date(2026, 12, 2), card_.id, salary_.id,
                              Eur(5000), ""));

  EXPECT_EQ(
      December(),
      (std::vector<CurrencyReport>{
          {
              .currency = kEur,
              .expenses = {.total = Eur(0), .rows = {}},
              .income = {.total = Eur(5000), .rows = {Row(salary_, Eur(5000))}},
              .net = Eur(5000),
          },
          {
              .currency = kUsd,
              .expenses = {.total = Usd(1200),
                           .rows = {Row(transport_, Usd(1200))}},
              .income = {.total = Usd(0), .rows = {}},
              .net = Usd(-1200),
          },
      }));
}

// A refund counts on its own date (ADR-0022): in a later month its category
// is negative and the net goes up. A category refunded in full is still
// shown, with zero.
TEST_F(ReportServiceTest, RefundsCountOnTheirOwnDate) {
  const Category travel = AddCategory("Travel", CategoryKind::kExpense);
  Post(OperationDraft::Expense(Date(2026, 11, 20), card_.id, travel.id,
                               Eur(8000), ""));
  Post(OperationDraft::Refund(Date(2026, 12, 2), card_.id, travel.id, Eur(5000),
                              "", std::nullopt));
  Post(OperationDraft::Expense(Date(2026, 12, 3), card_.id, transport_.id,
                               Eur(2000), ""));
  Post(OperationDraft::Refund(Date(2026, 12, 4), card_.id, transport_.id,
                              Eur(2000), "", std::nullopt));

  EXPECT_EQ(December(), (std::vector<CurrencyReport>{{
                            .currency = kEur,
                            .expenses = {.total = Eur(-5000),
                                         .rows =
                                             {
                                                 Row(transport_, Eur(0)),
                                                 Row(travel, Eur(-5000)),
                                             }},
                            .income = {.total = Eur(0), .rows = {}},
                            .net = Eur(5000),
                        }}));
}

// A joint expense counts your share (ADR-0023), also when the account
// filter picks it by the paying account (ADR-0025).
TEST_F(ReportServiceTest, JointExpenseCountsYourShare) {
  const Person anna = person_service_.Create("Anna").value();
  const Account anna_eur = debt_service_.DebtAccount(anna.id, kEur).value();
  Post(OperationDraft::Expense(
      Date(2026, 12, 9), card_.id, restaurants_.id, Eur(9000), "dinner",
      {{.account_id = anna_eur.id, .amount = Eur(6000)}}));
  const std::vector<ReportRow> your_share = {
      Row(food_, Eur(3000), {Line(restaurants_, Eur(3000))}),
  };

  EXPECT_EQ(December().front().expenses.rows, your_share);
  EXPECT_EQ(December({.account_id = card_.id}).front().expenses.rows,
            your_share);
}

// The filter picks the operations: here a label and a group.
TEST_F(ReportServiceTest, AppliesTheFilter) {
  const LabelId trip = label_service_.Create("Trip").value().id;
  Post(OperationDraft::Expense(Date(2026, 12, 1), card_.id, groceries_.id,
                               Eur(1000), ""),
       {trip});
  Post(OperationDraft::Expense(Date(2026, 12, 2), card_.id, transport_.id,
                               Eur(2000), ""),
       {trip});
  Post(OperationDraft::Expense(Date(2026, 12, 3), card_.id, restaurants_.id,
                               Eur(4000), ""));

  EXPECT_EQ(December({.label_id = trip}).front().expenses.total, Eur(3000));
  EXPECT_EQ(December({.category_id = food_.id}).front().expenses.rows,
            (std::vector<ReportRow>{
                Row(food_, Eur(5000),
                    {
                        Line(restaurants_, Eur(4000)),
                        Line(groceries_, Eur(1000)),
                    }),
            }));
}

}  // namespace
}  // namespace mymoney::core::test

#include <chrono>
#include <optional>
#include <vector>

#include <gtest/gtest.h>

#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/strong_id.h"
#include "core/test_util.h"

namespace mymoney::core {
namespace {

using test::Date;
using test::Eur;
using test::Usd;

constexpr AccountId kCash(1);
constexpr AccountId kCard(2);
constexpr CategoryId kFood(10);
constexpr CategoryId kSalary(20);

TEST(OperationDraftTest, ExpenseIsOneNegativeMovementWithCategory) {
  const Result<OperationDraft> draft = OperationDraft::Expense(
      Date(2026, 10, 18), kCash, kFood, Eur(1250), "lunch");

  ASSERT_TRUE(draft.has_value()) << draft.error().message;
  EXPECT_EQ(draft->type(), OperationType::kExpense);
  EXPECT_EQ(draft->date(), Date(2026, 10, 18));
  EXPECT_EQ(draft->comment(), "lunch");
  EXPECT_EQ(
      draft->movements(),
      (std::vector<Movement>{
          {.account_id = kCash, .category_id = kFood, .amount = Eur(-1250)}}));
}

TEST(OperationDraftTest, IncomeIsOnePositiveMovementWithCategory) {
  const Result<OperationDraft> draft = OperationDraft::Income(
      Date(2026, 10, 1), kCard, kSalary, Eur(300000), "");

  ASSERT_TRUE(draft.has_value()) << draft.error().message;
  EXPECT_EQ(draft->type(), OperationType::kIncome);
  EXPECT_EQ(draft->movements(),
            (std::vector<Movement>{{.account_id = kCard,
                                    .category_id = kSalary,
                                    .amount = Eur(300000)}}));
}

TEST(OperationDraftTest, TransferIsTwoMovementsWithoutCategory) {
  const Result<OperationDraft> draft = OperationDraft::Transfer(
      Date(2026, 10, 2), kCard, Eur(5000), kCash, Eur(5000), "ATM");

  ASSERT_TRUE(draft.has_value()) << draft.error().message;
  EXPECT_EQ(draft->type(), OperationType::kTransfer);
  EXPECT_EQ(draft->movements(), (std::vector<Movement>{
                                    {.account_id = kCard,
                                     .category_id = std::nullopt,
                                     .amount = Eur(-5000)},
                                    {.account_id = kCash,
                                     .category_id = std::nullopt,
                                     .amount = Eur(5000)},
                                }));
}

TEST(OperationDraftTest, RefundIsOnePositiveMovementWithItsLink) {
  const Result<OperationDraft> draft =
      OperationDraft::Refund(Date(2026, 11, 8), kCard, kFood, Eur(9000),
                             "ticket returned", OperationId(7));

  ASSERT_TRUE(draft.has_value()) << draft.error().message;
  EXPECT_EQ(draft->type(), OperationType::kRefund);
  EXPECT_EQ(draft->refund_of(), OperationId(7));
  EXPECT_EQ(draft->movements(), (std::vector<Movement>{{.account_id = kCard,
                                                        .category_id = kFood,
                                                        .amount = Eur(9000)}}));
}

TEST(OperationDraftTest, OnlyARefundHasALink) {
  EXPECT_EQ(OperationDraft::Refund(Date(2026, 11, 8), kCard, kFood, Eur(100),
                                   "cashback", std::nullopt)
                ->refund_of(),
            std::nullopt);
  EXPECT_EQ(
      OperationDraft::Expense(Date(2026, 11, 8), kCard, kFood, Eur(100), "")
          ->refund_of(),
      std::nullopt);
}

TEST(OperationDraftTest, TransferBetweenCurrenciesHasIndependentAmounts) {
  // 100.00 EUR bought 108.50 USD - the rate of this particular exchange.
  const Result<OperationDraft> draft = OperationDraft::Transfer(
      Date(2026, 10, 3), kCard, Eur(10000), kCash, Usd(10850), "exchange");

  ASSERT_TRUE(draft.has_value()) << draft.error().message;
  EXPECT_EQ(draft->movements().front().amount, Eur(-10000));
  EXPECT_EQ(draft->movements().back().amount, Usd(10850));
}

TEST(OperationDraftTest, RejectsInvalidDate) {
  const auto draft =
      OperationDraft::Expense(Date(2026, 2, 30), kCash, kFood, Eur(100), "");

  ASSERT_FALSE(draft.has_value());
  EXPECT_EQ(draft.error().code, ErrorCode::kInvalidArgument);
}

TEST(OperationDraftTest, RejectsZeroAndNegativeAmounts) {
  for (const Money amount : {Eur(0), Eur(-100)}) {
    const auto expense =
        OperationDraft::Expense(Date(2026, 10, 18), kCash, kFood, amount, "");
    const auto transfer = OperationDraft::Transfer(Date(2026, 10, 18), kCash,
                                                   amount, kCard, amount, "");

    ASSERT_FALSE(expense.has_value());
    EXPECT_EQ(expense.error().code, ErrorCode::kInvalidArgument);
    ASSERT_FALSE(transfer.has_value());
    EXPECT_EQ(transfer.error().code, ErrorCode::kInvalidArgument);
  }
}

TEST(OperationDraftTest, RefundRejectsZeroAndNegativeAmounts) {
  for (const Money amount : {Eur(0), Eur(-100)}) {
    const auto refund = OperationDraft::Refund(Date(2026, 10, 18), kCash, kFood,
                                               amount, "", std::nullopt);

    ASSERT_FALSE(refund.has_value());
    EXPECT_EQ(refund.error().code, ErrorCode::kInvalidArgument);
  }
}

TEST(OperationDraftTest, RejectsAmountsAboveTheInputLimit) {
  const Money too_much(Money::kMaxInputMinorUnits + 1, test::kEur);
  const Money limit(Money::kMaxInputMinorUnits, test::kEur);

  EXPECT_FALSE(
      OperationDraft::Income(Date(2026, 1, 1), kCash, kSalary, too_much, "")
          .has_value());
  EXPECT_TRUE(
      OperationDraft::Income(Date(2026, 1, 1), kCash, kSalary, limit, "")
          .has_value());
}

TEST(OperationDraftTest, RejectsTransferToTheSameAccount) {
  const auto draft = OperationDraft::Transfer(Date(2026, 10, 18), kCash,
                                              Eur(100), kCash, Eur(100), "");

  ASSERT_FALSE(draft.has_value());
  EXPECT_EQ(draft.error().code, ErrorCode::kRuleViolation);
}

TEST(OperationDraftTest, RejectsUnequalAmountsInOneCurrency) {
  const auto draft =
      OperationDraft::Transfer(Date(2026, 10, 18), kCard, Eur(10100), kCash,
                               Eur(10000), "transfer with a fee");

  ASSERT_FALSE(draft.has_value());
  EXPECT_EQ(draft.error().code, ErrorCode::kRuleViolation);
}

// --- Joint expenses (ADR-0023)

constexpr AccountId kAnna(31);
constexpr AccountId kBoris(32);

TEST(OperationDraftTest, JointExpenseHasAMovementPerShare) {
  const Result<OperationDraft> draft = OperationDraft::Expense(
      Date(2026, 12, 9), kCard, kFood, Eur(9000), "dinner",
      {
          {.account_id = kAnna, .amount = Eur(3000)},
          {.account_id = kBoris, .amount = Eur(3000)},
      });

  ASSERT_TRUE(draft.has_value()) << draft.error().message;
  EXPECT_EQ(draft->type(), OperationType::kExpense);
  EXPECT_EQ(
      draft->movements(),
      (std::vector<Movement>{
          {.account_id = kCard, .category_id = kFood, .amount = Eur(-9000)},
          {.account_id = kAnna, .category_id = kFood, .amount = Eur(3000)},
          {.account_id = kBoris, .category_id = kFood, .amount = Eur(3000)},
      }));
  EXPECT_TRUE(draft->has_shares());
  EXPECT_EQ(draft->shares(),
            (std::vector<Share>{{.account_id = kAnna, .amount = Eur(3000)},
                                {.account_id = kBoris, .amount = Eur(3000)}}));
}

TEST(OperationDraftTest, OnlyAJointExpenseHasShares) {
  const OperationDraft expense =
      OperationDraft::Expense(Date(2026, 12, 9), kCard, kFood, Eur(100), "")
          .value();
  const OperationDraft transfer =
      OperationDraft::Transfer(Date(2026, 12, 9), kCard, Eur(100), kAnna,
                               Eur(100), "")
          .value();

  EXPECT_FALSE(expense.has_shares());
  EXPECT_TRUE(expense.shares().empty());
  EXPECT_FALSE(transfer.has_shares());
  EXPECT_TRUE(transfer.shares().empty());
}

TEST(OperationDraftTest, SharesMayTakeTheWholeExpense) {
  // Paying entirely for someone else: your share is zero.
  const Result<OperationDraft> draft =
      OperationDraft::Expense(Date(2026, 12, 9), kCard, kFood, Eur(5000), "",
                              {{.account_id = kAnna, .amount = Eur(5000)}});

  EXPECT_TRUE(draft.has_value());
}

TEST(OperationDraftTest, EqualShareRoundsDownForTheOthers) {
  EXPECT_EQ(EqualShare(Eur(9000), 2), Eur(3000));
  // 100.00 between three: the others 33.33 each, your share 33.34.
  EXPECT_EQ(EqualShare(Eur(10000), 2), Eur(3333));
  EXPECT_EQ(EqualShare(Eur(1), 1), Eur(0));
  EXPECT_EQ(EqualShare(Usd(10001), 1), Usd(5000));
}

TEST(OperationDraftTest, RejectsBadShares) {
  struct Case {
    const char* what;
    std::vector<Share> shares;
    ErrorCode code;
  };
  const std::vector<Case> cases{
      {
          .what = "zero",
          .shares = {{.account_id = kAnna, .amount = Eur(0)}},
          .code = ErrorCode::kInvalidArgument,
      },
      {
          .what = "another currency",
          .shares = {{.account_id = kAnna, .amount = Usd(100)}},
          .code = ErrorCode::kRuleViolation,
      },
      {
          .what = "on the paying account",
          .shares = {{.account_id = kCard, .amount = Eur(100)}},
          .code = ErrorCode::kRuleViolation,
      },
      {
          .what = "the same account twice",
          .shares =
              {
                  {.account_id = kAnna, .amount = Eur(100)},
                  {.account_id = kAnna, .amount = Eur(100)},
              },
          .code = ErrorCode::kRuleViolation,
      },
      {
          .what = "more than the expense",
          .shares =
              {
                  {.account_id = kAnna, .amount = Eur(5000)},
                  {.account_id = kBoris, .amount = Eur(4001)},
              },
          .code = ErrorCode::kRuleViolation,
      },
  };
  for (const Case& c : cases) {
    const Result<OperationDraft> draft = OperationDraft::Expense(
        Date(2026, 12, 9), kCard, kFood, Eur(9000), "", c.shares);

    ASSERT_FALSE(draft.has_value()) << c.what;
    EXPECT_EQ(draft.error().code, c.code) << c.what;
  }
}

TEST(OperationDraftTest, StartsWithoutLabels) {
  const OperationDraft draft =
      OperationDraft::Transfer(Date(2026, 8, 3), kCash, Eur(100), kCard,
                               Eur(100), "")
          .value();

  EXPECT_TRUE(draft.labels().empty());
}

TEST(OperationDraftTest, KeepsLabelsSortedAndOnce) {
  OperationDraft draft =
      OperationDraft::Expense(Date(2026, 8, 3), kCash, kFood, Eur(1250), "")
          .value();
  const OperationDraft without_labels = draft;

  draft.SetLabels({LabelId(7), LabelId(3), LabelId(7)});

  EXPECT_EQ(draft.labels(), (std::vector<LabelId>{LabelId(3), LabelId(7)}));
  // Labels are part of the operation: a draft with other labels differs.
  EXPECT_NE(draft, without_labels);
  draft.SetLabels({});
  EXPECT_EQ(draft, without_labels);
}

}  // namespace
}  // namespace mymoney::core

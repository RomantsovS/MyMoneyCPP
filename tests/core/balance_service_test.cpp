#include "core/services/balance_service.h"

#include <chrono>
#include <optional>
#include <vector>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/services_test_base.h"
#include "core/strong_id.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

class BalanceServiceTest : public ServicesTestBase {
 protected:
  void Post(const Result<OperationDraft>& draft) {
    ASSERT_TRUE(draft.has_value()) << draft.error().message;
    const Result<Operation> posted = operation_service_.Post(*draft);
    ASSERT_TRUE(posted.has_value()) << posted.error().message;
  }

  Account cash_ = AddAccount("Cash");
  Account card_ = AddAccount("Card");
  Account dollars_ = AddAccount("Dollars", kUsd);
  Category food_ = AddCategory("Food", CategoryKind::kExpense);
  Category salary_ = AddCategory("Salary", CategoryKind::kIncome);
};

TEST_F(BalanceServiceTest, NewAccountHasZeroBalance) {
  EXPECT_EQ(balance_service_.GetBalance(cash_.id), Money::Zero(kEur));
}

TEST_F(BalanceServiceTest, BalanceIsTheSumOfAllMovements) {
  Post(OperationDraft::Income(Date(2026, 10, 1), card_.id, salary_.id,
                              Eur(300000), "salary"));
  Post(OperationDraft::Transfer(Date(2026, 10, 2), card_.id, Eur(5000),
                                cash_.id, Eur(5000), "ATM"));
  Post(OperationDraft::Expense(Date(2026, 10, 3), cash_.id, food_.id, Eur(1250),
                               "lunch"));

  EXPECT_EQ(balance_service_.GetBalance(card_.id), Eur(295000));
  EXPECT_EQ(balance_service_.GetBalance(cash_.id), Eur(3750));
}

TEST_F(BalanceServiceTest, TransferBetweenCurrenciesChangesBothBalances) {
  Post(OperationDraft::Transfer(Date(2026, 10, 3), card_.id, Eur(10000),
                                dollars_.id, Usd(10850), "exchange"));

  EXPECT_EQ(balance_service_.GetBalance(card_.id), Eur(-10000));
  EXPECT_EQ(balance_service_.GetBalance(dollars_.id), Usd(10850));
}

TEST_F(BalanceServiceTest, BalanceOnADateIgnoresLaterOperations) {
  Post(OperationDraft::Income(Date(2026, 10, 1), card_.id, salary_.id,
                              Eur(300000), ""));
  Post(OperationDraft::Expense(Date(2026, 10, 15), card_.id, food_.id,
                               Eur(2000), ""));

  EXPECT_EQ(balance_service_.GetBalance(card_.id, Date(2026, 10, 14)),
            Eur(300000));
  EXPECT_EQ(balance_service_.GetBalance(card_.id, Date(2026, 10, 15)),
            Eur(298000));
}

TEST_F(BalanceServiceTest, UnknownAccountHasNoBalance) {
  const Result<Money> balance = balance_service_.GetBalance(AccountId(999));

  ASSERT_FALSE(balance.has_value());
  EXPECT_EQ(balance.error().code, ErrorCode::kNotFound);
}

// --- The balance check (ADR-0021) ------------------------------------------

class BalanceCheckTest : public ServicesTestBase {
 protected:
  Operation Post(const Result<OperationDraft>& draft) {
    return operation_service_.Post(draft.value()).value();
  }

  Result<std::vector<BalanceWarning>> Check(
      const Result<OperationDraft>& draft,
      std::optional<OperationId> replaced = std::nullopt) {
    return balance_service_.CheckDraft(draft.value(), replaced);
  }

  [[nodiscard]] Result<OperationDraft> Spend(std::chrono::year_month_day date,
                                             const Account& account,
                                             Money amount) const {
    return OperationDraft::Expense(date, account.id, food_.id, amount, "");
  }

  [[nodiscard]] Result<OperationDraft> Earn(std::chrono::year_month_day date,
                                            const Account& account,
                                            Money amount) const {
    return OperationDraft::Income(date, account.id, salary_.id, amount, "");
  }

  BalanceWarning Warning(const Account& account, Money lowest,
                         std::chrono::year_month_day date) {
    return {
        .account = accounts_.Get(account.id).value(),
        .lowest = lowest,
        .date = date,
    };
  }

  Account cash_ = AddAccount("Cash");
  Account card_ = AddAccount("Card");
  Account dollars_ = AddAccount("Dollars", kUsd);
  Account credit_ =
      account_service_
          .Create(
              {.name = "Credit card", .currency = kEur, .allow_negative = true})
          .value();
  Category food_ = AddCategory("Food", CategoryKind::kExpense);
  Category salary_ = AddCategory("Salary", CategoryKind::kIncome);
};

using Warnings = std::vector<BalanceWarning>;

TEST_F(BalanceCheckTest, AnExpenseWithinTheBalanceIsFine) {
  Post(Earn(Date(2026, 10, 1), card_, Eur(10000)));

  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(10000))), Warnings{});
}

TEST_F(BalanceCheckTest, AnExpenseBelowZeroWarns) {
  Post(Earn(Date(2026, 10, 1), card_, Eur(10000)));

  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(15000))),
            Warnings{Warning(card_, Eur(-5000), Date(2026, 10, 5))});
}

TEST_F(BalanceCheckTest, ALaterDayCanGoBelowZero) {
  Post(Earn(Date(2026, 10, 1), card_, Eur(10000)));
  Post(Spend(Date(2026, 10, 10), card_, Eur(8000)));

  // 5 Oct ends at 70.00, but 10 Oct at -10.00.
  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(3000))),
            Warnings{Warning(card_, Eur(-1000), Date(2026, 10, 10))});
}

TEST_F(BalanceCheckTest, AnIncomeLaterTheSameDayCovers) {
  Post(Earn(Date(2026, 10, 1), card_, Eur(10000)));
  Post(Earn(Date(2026, 10, 5), card_, Eur(6000)));

  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(15000))), Warnings{});
}

TEST_F(BalanceCheckTest, AnyBalanceBelowZeroCountsFromTheChangedDayOn) {
  // The card is already below zero from 20 Oct on.
  Post(Earn(Date(2026, 10, 1), card_, Eur(10000)));
  Post(Spend(Date(2026, 10, 20), card_, Eur(20000)));

  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(1000))),
            Warnings{Warning(card_, Eur(-11000), Date(2026, 10, 20))});
}

TEST_F(BalanceCheckTest, DaysBeforeTheChangeDoNotCount) {
  // The cash was below zero on 3 Oct only: -1.00.
  Post(Earn(Date(2026, 10, 1), cash_, Eur(10000)));
  Post(Spend(Date(2026, 10, 3), cash_, Eur(10100)));
  Post(Earn(Date(2026, 10, 4), cash_, Eur(50000)));

  EXPECT_EQ(Check(Spend(Date(2026, 10, 10), cash_, Eur(1000))), Warnings{});
}

TEST_F(BalanceCheckTest, AnAccountThatMayGoBelowZeroNeverWarns) {
  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), credit_, Eur(50000))), Warnings{});
}

TEST_F(BalanceCheckTest, OnlyAccountsTheChangeLowersAreChecked) {
  const Operation expense = Post(Spend(Date(2026, 10, 1), card_, Eur(10000)));

  // An income into an account below zero does not warn ...
  EXPECT_EQ(Check(Earn(Date(2026, 10, 2), card_, Eur(1000))), Warnings{});
  // ... nor does a new comment on a stored expense.
  EXPECT_EQ(Check(OperationDraft::Expense(Date(2026, 10, 1), card_.id, food_.id,
                                          Eur(10000), "lunch"),
                  expense.id),
            Warnings{});
  // Any expense on it does.
  EXPECT_EQ(Check(Spend(Date(2026, 10, 2), card_, Eur(1))),
            Warnings{Warning(card_, Eur(-10001), Date(2026, 10, 2))});
}

TEST_F(BalanceCheckTest, ATransferChecksItsSource) {
  Post(Earn(Date(2026, 10, 1), card_, Eur(1000)));

  EXPECT_EQ(
      Check(OperationDraft::Transfer(Date(2026, 10, 3), card_.id, Eur(5000),
                                     dollars_.id, Usd(5400), "")),
      Warnings{Warning(card_, Eur(-4000), Date(2026, 10, 3))});
  EXPECT_EQ(Check(OperationDraft::Transfer(Date(2026, 10, 3), dollars_.id,
                                           Usd(5400), card_.id, Eur(5000), "")),
            Warnings{Warning(dollars_, Usd(-5400), Date(2026, 10, 3))});
}

TEST_F(BalanceCheckTest, ALargerAmountInAnEditWarns) {
  Post(Earn(Date(2026, 10, 1), card_, Eur(10000)));
  const Operation expense = Post(Spend(Date(2026, 10, 5), card_, Eur(8000)));

  // The stored 80.00 is replaced, not added to.
  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(9000)), expense.id),
            Warnings{});
  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(12000)), expense.id),
            Warnings{Warning(card_, Eur(-2000), Date(2026, 10, 5))});
}

TEST_F(BalanceCheckTest, MovingAnExpenseEarlierCanWarn) {
  Post(Earn(Date(2026, 10, 10), card_, Eur(10000)));
  const Operation expense = Post(Spend(Date(2026, 10, 12), card_, Eur(5000)));

  // Before the income came in.
  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(5000)), expense.id),
            Warnings{Warning(card_, Eur(-5000), Date(2026, 10, 5))});
  // Later only raises the balances in between.
  EXPECT_EQ(Check(Spend(Date(2026, 10, 20), card_, Eur(5000)), expense.id),
            Warnings{});
}

TEST_F(BalanceCheckTest, MovingAnExpenseToAnotherAccountChecksThatOne) {
  Post(Earn(Date(2026, 10, 1), card_, Eur(10000)));
  const Operation expense = Post(Spend(Date(2026, 10, 5), card_, Eur(8000)));

  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), cash_, Eur(8000)), expense.id),
            Warnings{Warning(cash_, Eur(-8000), Date(2026, 10, 5))});
}

TEST_F(BalanceCheckTest, DeletingAnIncomeCanWarn) {
  const Operation income = Post(Earn(Date(2026, 10, 1), card_, Eur(10000)));
  const Operation expense = Post(Spend(Date(2026, 10, 5), card_, Eur(8000)));

  EXPECT_EQ(balance_service_.CheckDelete(income.id),
            Warnings{Warning(card_, Eur(-8000), Date(2026, 10, 5))});
  EXPECT_EQ(balance_service_.CheckDelete(expense.id), Warnings{});
}

TEST_F(BalanceCheckTest, UnknownOperationsAndAccountsAreErrors) {
  EXPECT_EQ(balance_service_.CheckDelete(OperationId(999)).error().code,
            ErrorCode::kNotFound);
  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), card_, Eur(100)), OperationId(999))
                .error()
                .code,
            ErrorCode::kNotFound);
  const Account unknown{.id = AccountId(999), .name = "?", .currency = kEur};
  EXPECT_EQ(Check(Spend(Date(2026, 10, 5), unknown, Eur(100))).error().code,
            ErrorCode::kNotFound);
}

}  // namespace
}  // namespace mymoney::core::test

// People's debt accounts in operations and joint expenses (ADR-0023), as
// OperationService posts them.

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/services/operation_service.h"
#include "core/services_test_base.h"
#include "core/strong_id.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

class JointExpenseTest : public ServicesTestBase {
 protected:
  // The current balance of an account, in minor units.
  std::int64_t Balance(const Account& account) {
    return operations_.SumMovements(account.id, std::nullopt).value();
  }

  // The sum of all movements with `category`, in minor units: what the
  // report (M7f) will count.
  std::int64_t CategoryTotal(const Category& category) {
    std::int64_t total = 0;
    for (const Operation& operation : operations_.List({}).value()) {
      for (const Movement& movement : operation.draft.movements()) {
        if (movement.category_id == category.id) {
          total += movement.amount.minor_units();
        }
      }
    }
    return total;
  }

  static OperationDraft Dinner(const Account& payer, std::vector<Share> shares,
                               const Category& category) {
    return OperationDraft::Expense(Date(2026, 12, 9), payer.id, category.id,
                                   Eur(9000), "dinner", std::move(shares))
        .value();
  }

  static std::optional<ErrorCode> CodeOf(const Result<Operation>& result) {
    if (result.has_value()) {
      return std::nullopt;
    }
    return result.error().code;
  }

  Account card_ = AddAccount("Card");
  Account cash_ = AddAccount("Cash");
  Category food_ = AddCategory("Food", CategoryKind::kExpense);
  Category salary_ = AddCategory("Salary", CategoryKind::kIncome);
  Person anna_ = person_service_.Create("Anna").value();
  Person boris_ = person_service_.Create("Boris").value();
  Account anna_eur_ = debt_service_.DebtAccount(anna_.id, kEur).value();
  Account boris_eur_ = debt_service_.DebtAccount(boris_.id, kEur).value();
};

TEST_F(JointExpenseTest, TheCategoryCountsOnlyYourShare) {
  const Result<Operation> dinner = operation_service_.Post(
      Dinner(card_,
             {
                 {.account_id = anna_eur_.id, .amount = Eur(3000)},
                 {.account_id = boris_eur_.id, .amount = Eur(3000)},
             },
             food_));

  ASSERT_TRUE(dinner.has_value()) << dinner.error().message;
  EXPECT_EQ(Balance(card_), -9000);
  EXPECT_EQ(Balance(anna_eur_), 3000);  // Anna owes you 30.00
  EXPECT_EQ(Balance(boris_eur_), 3000);
  EXPECT_EQ(CategoryTotal(food_), -3000);
  EXPECT_EQ(operations_.Get(dinner->id)->draft.shares().size(), 2U);
}

TEST_F(JointExpenseTest, LendingAndRepayingAreTransfers) {
  ASSERT_TRUE(operation_service_.Post(
      OperationDraft::Transfer(Date(2026, 12, 1), card_.id, Eur(10000),
                               anna_eur_.id, Eur(10000), "lent")
          .value()));
  ASSERT_TRUE(operation_service_.Post(
      OperationDraft::Transfer(Date(2026, 12, 5), anna_eur_.id, Eur(4000),
                               cash_.id, Eur(4000), "paid back")
          .value()));

  EXPECT_EQ(Balance(anna_eur_), 6000);
  EXPECT_EQ(Balance(card_), -10000);
  EXPECT_EQ(Balance(cash_), 4000);
}

// ADR-0023 amendment (2026-12-21): Anna paid the whole dinner, 30.00 of it
// is yours; and she took over a debt of 50.00 as your income.
TEST_F(JointExpenseTest, APersonCanPayAnExpenseOrGetAnIncome) {
  const Result<Operation> paid_by_anna = operation_service_.Post(
      OperationDraft::Expense(Date(2026, 12, 9), anna_eur_.id, food_.id,
                              Eur(3000), "Anna paid the dinner")
          .value());
  const Result<Operation> taken_over = operation_service_.Post(
      OperationDraft::Income(Date(2026, 12, 10), anna_eur_.id, salary_.id,
                             Eur(5000), "")
          .value());

  ASSERT_TRUE(paid_by_anna.has_value()) << paid_by_anna.error().message;
  ASSERT_TRUE(taken_over.has_value()) << taken_over.error().message;
  EXPECT_EQ(Balance(anna_eur_), 2000);  // -30.00 + 50.00: she owes you 20.00
  EXPECT_EQ(CategoryTotal(food_), -3000);
  EXPECT_EQ(CategoryTotal(salary_), 5000);
}

TEST_F(JointExpenseTest, DebtAccountsGetNoRefundsAndPayNoJointExpense) {
  const auto post = [&](const Result<OperationDraft>& draft) {
    return operation_service_.Post(draft.value());
  };
  const CategoryId food = food_.id;
  const auto date = Date(2026, 12, 9);

  const Result<Operation> refund = post(OperationDraft::Refund(
      date, anna_eur_.id, food, Eur(100), "", std::nullopt));
  const Result<Operation> joint = post(OperationDraft::Expense(
      date, anna_eur_.id, food, Eur(100), "",
      {{.account_id = boris_eur_.id, .amount = Eur(50)}}));
  // A share goes to a person's account, not to one of yours.
  const Result<Operation> own_share = post(
      OperationDraft::Expense(date, card_.id, food, Eur(100), "",
                              {{.account_id = cash_.id, .amount = Eur(50)}}));

  ASSERT_FALSE(refund.has_value());
  EXPECT_EQ(refund.error().message,
            "a refund goes to one of your own accounts, not to Anna's account "
            "in EUR");
  ASSERT_FALSE(joint.has_value());
  EXPECT_EQ(joint.error().message,
            "a joint expense is paid from one of your own accounts, not from "
            "Anna's account in EUR");
  EXPECT_EQ(CodeOf(own_share), ErrorCode::kRuleViolation);
  EXPECT_TRUE(operations_.List({})->empty());
}

TEST_F(JointExpenseTest, ErrorsNameThePerson) {
  ASSERT_TRUE(person_service_.Archive(anna_.id));
  const Account boris_usd = accounts_.AddDebtAccount(boris_.id, kUsd).value();

  const Result<Operation> archived = operation_service_.Post(
      Dinner(card_, {{.account_id = anna_eur_.id, .amount = Eur(100)}}, food_));
  const Result<Operation> currency = operation_service_.Post(
      OperationDraft::Transfer(Date(2026, 12, 9), card_.id, Eur(100),
                               boris_usd.id, Eur(100), "")
          .value());

  ASSERT_FALSE(archived.has_value());
  EXPECT_EQ(archived.error().message,
            "Anna's account in EUR is archived and gets no new operations");
  ASSERT_FALSE(currency.has_value());
  EXPECT_EQ(currency.error().message,
            "Boris's account in USD is in USD, the amount is in EUR");
}

TEST_F(JointExpenseTest, AJointExpenseCannotBeRefundedWithALink) {
  const Operation dinner =
      operation_service_
          .Post(Dinner(card_,
                       {{.account_id = anna_eur_.id, .amount = Eur(3000)}},
                       food_))
          .value();

  const Result<Operation> refund = operation_service_.Post(
      OperationDraft::Refund(Date(2026, 12, 10), card_.id, food_.id, Eur(9000),
                             "", dinner.id)
          .value());

  ASSERT_FALSE(refund.has_value());
  EXPECT_EQ(refund.error().code, ErrorCode::kRuleViolation);
}

TEST_F(JointExpenseTest, AnExpenseWithRefundsCannotBeShared) {
  const Operation lunch =
      operation_service_.Post(Dinner(card_, {}, food_)).value();
  ASSERT_TRUE(operation_service_.Post(
      OperationDraft::Refund(Date(2026, 12, 10), card_.id, food_.id, Eur(1000),
                             "", lunch.id)
          .value()));

  const Result<Operation> shared = operation_service_.Update(
      lunch.id,
      Dinner(card_, {{.account_id = anna_eur_.id, .amount = Eur(3000)}},
             food_));

  ASSERT_FALSE(shared.has_value());
  EXPECT_EQ(shared.error().message,
            "this expense has refunds; it cannot be shared");
}

TEST_F(JointExpenseTest, AJointExpenseCanBeEdited) {
  const Operation dinner =
      operation_service_
          .Post(Dinner(card_,
                       {
                           {.account_id = anna_eur_.id, .amount = Eur(3000)},
                           {.account_id = boris_eur_.id, .amount = Eur(3000)},
                       },
                       food_))
          .value();

  // Boris did not come after all.
  ASSERT_TRUE(operation_service_.Update(
      dinner.id,
      Dinner(card_, {{.account_id = anna_eur_.id, .amount = Eur(4500)}},
             food_)));

  EXPECT_EQ(Balance(anna_eur_), 4500);
  EXPECT_EQ(Balance(boris_eur_), 0);
  EXPECT_EQ(CategoryTotal(food_), -4500);
}

}  // namespace
}  // namespace mymoney::core::test

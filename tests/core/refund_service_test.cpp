#include "core/services/refund_service.h"

#include <chrono>
#include <optional>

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

class RefundServiceTest : public ServicesTestBase {
 protected:
  Account cash_ = AddAccount("Cash");
  Account card_ = AddAccount("Card");
  Category food_ = AddCategory("Food", CategoryKind::kExpense);
  Category salary_ = AddCategory("Salary", CategoryKind::kIncome);
  // 100.00 EUR on 1 Nov.
  Operation ticket_ = Post(Ticket(Eur(10000)));

  Operation Post(const OperationDraft& draft) {
    return operation_service_.Post(draft).value();
  }

  [[nodiscard]] OperationDraft Ticket(Money amount) const {
    return OperationDraft::Expense(Date(2026, 11, 1), cash_.id, food_.id,
                                   amount, "ticket")
        .value();
  }

  // A refund of the ticket to the card.
  [[nodiscard]] OperationDraft Refund(Money amount) const {
    return OperationDraft::Refund(Date(2026, 11, 8), card_.id, food_.id, amount,
                                  "", ticket_.id)
        .value();
  }

  // The warning that the ticket, as `expense`, has `refunded` back.
  [[nodiscard]] RefundWarning Warning(const OperationDraft& expense,
                                      Money refunded) const {
    return {
        .expense = {.id = ticket_.id, .draft = expense},
        .refunded = refunded,
    };
  }
};

TEST_F(RefundServiceTest, RefundsUpToTheExpenseDoNotWarn) {
  Post(Refund(Eur(6000)));

  EXPECT_EQ(refund_service_.CheckDraft(Refund(Eur(4000))), std::nullopt);
}

TEST_F(RefundServiceTest, WarnsWhenTheRefundsWouldExceedTheExpense) {
  Post(Refund(Eur(6000)));

  EXPECT_EQ(refund_service_.CheckDraft(Refund(Eur(4001))),
            Warning(Ticket(Eur(10000)), Eur(10001)));
}

TEST_F(RefundServiceTest, AnEditedRefundCountsOnceWithItsNewAmount) {
  Post(Refund(Eur(3000)));
  const Operation edited = Post(Refund(Eur(6000)));

  EXPECT_EQ(refund_service_.CheckDraft(Refund(Eur(7000)), edited.id),
            std::nullopt);
  EXPECT_EQ(refund_service_.CheckDraft(Refund(Eur(7001)), edited.id),
            Warning(Ticket(Eur(10000)), Eur(10001)));
}

TEST_F(RefundServiceTest, WarnsWhenAnExpenseIsEditedBelowItsRefunds) {
  Post(Refund(Eur(6000)));

  EXPECT_EQ(refund_service_.CheckDraft(Ticket(Eur(6000)), ticket_.id),
            std::nullopt);
  EXPECT_EQ(refund_service_.CheckDraft(Ticket(Eur(5999)), ticket_.id),
            Warning(Ticket(Eur(5999)), Eur(6000)));
}

TEST_F(RefundServiceTest, OtherOperationsNeverWarn) {
  const OperationDraft cashback =
      OperationDraft::Refund(Date(2026, 11, 8), card_.id, food_.id, Eur(99999),
                             "", std::nullopt)
          .value();
  const OperationDraft salary =
      OperationDraft::Income(Date(2026, 11, 8), card_.id, salary_.id,
                             Eur(99999), "")
          .value();

  EXPECT_EQ(refund_service_.CheckDraft(cashback), std::nullopt);
  EXPECT_EQ(refund_service_.CheckDraft(salary), std::nullopt);
  // A new expense has no refunds yet.
  EXPECT_EQ(refund_service_.CheckDraft(Ticket(Eur(1))), std::nullopt);
}

TEST_F(RefundServiceTest, UnknownOperationsAreNotFound) {
  const OperationDraft orphan =
      OperationDraft::Refund(Date(2026, 11, 8), card_.id, food_.id, Eur(100),
                             "", OperationId(999))
          .value();

  EXPECT_EQ(refund_service_.CheckDraft(orphan).error().code,
            ErrorCode::kNotFound);
  EXPECT_EQ(refund_service_.CheckDraft(Refund(Eur(100)), OperationId(999))
                .error()
                .code,
            ErrorCode::kNotFound);
}

}  // namespace
}  // namespace mymoney::core::test

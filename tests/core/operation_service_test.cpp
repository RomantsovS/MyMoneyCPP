#include "core/services/operation_service.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/repositories/operation_repository.h"
#include "core/services_test_base.h"
#include "core/strong_id.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

class OperationServiceTest : public ServicesTestBase {
 protected:
  Account cash_ = AddAccount("Cash");
  Account card_ = AddAccount("Card");
  Account dollars_ = AddAccount("Dollars", kUsd);
  Category food_ = AddCategory("Food", CategoryKind::kExpense);
  Category salary_ = AddCategory("Salary", CategoryKind::kIncome);
};

TEST_F(OperationServiceTest, PostsExpense) {
  const OperationDraft draft =
      OperationDraft::Expense(Date(2026, 10, 18), cash_.id, food_.id, Eur(1250),
                              "lunch")
          .value();

  const Result<Operation> operation = operation_service_.Post(draft);

  ASSERT_TRUE(operation.has_value()) << operation.error().message;
  EXPECT_EQ(operation->draft, draft);
  EXPECT_EQ(operations_.Get(operation->id), operation);
}

TEST_F(OperationServiceTest, PostsTransferBetweenCurrencies) {
  const OperationDraft draft =
      OperationDraft::Transfer(Date(2026, 10, 18), card_.id, Eur(10000),
                               dollars_.id, Usd(10850), "exchange")
          .value();

  EXPECT_TRUE(operation_service_.Post(draft).has_value());
}

TEST_F(OperationServiceTest, RejectsUnknownAccount) {
  const OperationDraft draft =
      OperationDraft::Expense(Date(2026, 10, 18), AccountId(999), food_.id,
                              Eur(100), "")
          .value();

  const Result<Operation> operation = operation_service_.Post(draft);

  ASSERT_FALSE(operation.has_value());
  EXPECT_EQ(operation.error().code, ErrorCode::kNotFound);
}

TEST_F(OperationServiceTest, RejectsArchivedAccount) {
  ASSERT_TRUE(account_service_.Archive(card_.id).has_value());
  // The archived account is the *target* of the transfer: every movement is
  // checked, not only the first one.
  const OperationDraft draft =
      OperationDraft::Transfer(Date(2026, 10, 18), cash_.id, Eur(100), card_.id,
                               Eur(100), "")
          .value();

  const Result<Operation> operation = operation_service_.Post(draft);

  ASSERT_FALSE(operation.has_value());
  EXPECT_EQ(operation.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(operations_.size(), 0U);  // nothing was stored
}

TEST_F(OperationServiceTest, RejectsAmountInAnotherCurrencyThanTheAccount) {
  const OperationDraft draft =
      OperationDraft::Expense(Date(2026, 10, 18), cash_.id, food_.id, Usd(100),
                              "")
          .value();

  const Result<Operation> operation = operation_service_.Post(draft);

  ASSERT_FALSE(operation.has_value());
  EXPECT_EQ(operation.error().code, ErrorCode::kRuleViolation);
}

TEST_F(OperationServiceTest, RejectsCategoryOfTheWrongKind) {
  const OperationDraft draft =
      OperationDraft::Expense(Date(2026, 10, 18), cash_.id, salary_.id,
                              Eur(100), "")
          .value();

  const Result<Operation> operation = operation_service_.Post(draft);

  ASSERT_FALSE(operation.has_value());
  EXPECT_EQ(operation.error().code, ErrorCode::kRuleViolation);
}

TEST_F(OperationServiceTest, RejectsGroupAsCategory) {
  const Category bills = AddGroup("Bills", CategoryKind::kExpense);
  const OperationDraft draft =
      OperationDraft::Expense(Date(2026, 10, 18), cash_.id, bills.id, Eur(100),
                              "")
          .value();

  const Result<Operation> operation = operation_service_.Post(draft);

  ASSERT_FALSE(operation.has_value());
  EXPECT_EQ(operation.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(operations_.size(), 0U);  // nothing was stored
}

TEST_F(OperationServiceTest, RejectsUnknownCategory) {
  const OperationDraft draft =
      OperationDraft::Income(Date(2026, 10, 18), cash_.id, CategoryId(999),
                             Eur(100), "")
          .value();

  const Result<Operation> operation = operation_service_.Post(draft);

  ASSERT_FALSE(operation.has_value());
  EXPECT_EQ(operation.error().code, ErrorCode::kNotFound);
}

// --- Update and Delete (ADR-0019)

TEST_F(OperationServiceTest, UpdatesAnOperationInPlace) {
  const Operation posted =
      operation_service_
          .Post(OperationDraft::Expense(Date(2026, 10, 18), cash_.id, food_.id,
                                        Eur(1250), "lunch")
                    .value())
          .value();
  const OperationDraft changed =
      OperationDraft::Expense(Date(2026, 10, 17), card_.id, food_.id, Eur(1500),
                              "dinner")
          .value();

  const Result<Operation> updated =
      operation_service_.Update(posted.id, changed);

  ASSERT_TRUE(updated.has_value()) << updated.error().message;
  EXPECT_EQ(updated->id, posted.id);
  EXPECT_EQ(operations_.Get(posted.id)->draft, changed);
  EXPECT_EQ(operations_.size(), 1U);
}

TEST_F(OperationServiceTest, UpdateChecksTheNewDraftLikePost) {
  const Operation posted =
      operation_service_
          .Post(OperationDraft::Expense(Date(2026, 10, 18), cash_.id, food_.id,
                                        Eur(100), "")
                    .value())
          .value();
  // An income category for an expense.
  const Result<Operation> updated = operation_service_.Update(
      posted.id, OperationDraft::Expense(Date(2026, 10, 18), cash_.id,
                                         salary_.id, Eur(100), "")
                     .value());

  ASSERT_FALSE(updated.has_value());
  EXPECT_EQ(updated.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(operations_.Get(posted.id)->draft.movements().front().category_id,
            food_.id);
}

TEST_F(OperationServiceTest, OperationsOfArchivedAccountsAreFrozen) {
  const Operation posted =
      operation_service_
          .Post(OperationDraft::Transfer(Date(2026, 10, 18), cash_.id, Eur(100),
                                         card_.id, Eur(100), "")
                    .value())
          .value();
  ASSERT_TRUE(account_service_.Archive(card_.id).has_value());

  // The archived account is only the target: still frozen.
  const Result<Operation> updated = operation_service_.Update(
      posted.id, OperationDraft::Expense(Date(2026, 10, 18), cash_.id, food_.id,
                                         Eur(100), "")
                     .value());
  const Status deleted = operation_service_.Delete(posted.id);

  ASSERT_FALSE(updated.has_value());
  EXPECT_EQ(updated.error().code, ErrorCode::kRuleViolation);
  ASSERT_FALSE(deleted.has_value());
  EXPECT_EQ(deleted.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(operations_.Get(posted.id)->draft, posted.draft);

  // Unarchived, it can be corrected again.
  ASSERT_TRUE(account_service_.Unarchive(card_.id).has_value());
  EXPECT_TRUE(operation_service_.Delete(posted.id).has_value());
  EXPECT_EQ(operations_.size(), 0U);
}

TEST_F(OperationServiceTest, UpdateCannotMoveAnOperationToAnArchivedAccount) {
  const Operation posted =
      operation_service_
          .Post(OperationDraft::Expense(Date(2026, 10, 18), cash_.id, food_.id,
                                        Eur(100), "")
                    .value())
          .value();
  ASSERT_TRUE(account_service_.Archive(card_.id).has_value());

  const Result<Operation> updated = operation_service_.Update(
      posted.id, OperationDraft::Expense(Date(2026, 10, 18), card_.id, food_.id,
                                         Eur(100), "")
                     .value());

  ASSERT_FALSE(updated.has_value());
  EXPECT_EQ(updated.error().code, ErrorCode::kRuleViolation);
}

TEST_F(OperationServiceTest, UpdateAndDeleteOfAnUnknownOperationAreNotFound) {
  const OperationDraft draft =
      OperationDraft::Expense(Date(2026, 10, 18), cash_.id, food_.id, Eur(100),
                              "")
          .value();

  EXPECT_EQ(operation_service_.Update(OperationId(999), draft).error().code,
            ErrorCode::kNotFound);
  EXPECT_EQ(operation_service_.Delete(OperationId(999)).error().code,
            ErrorCode::kNotFound);
}

// GoogleMock example: here the *interaction* is the point - a draft that
// breaks a rule must never reach the repository's Add().
class MockOperationRepository : public OperationRepository {
 public:
  MOCK_METHOD(Result<Operation>, Add, (const OperationDraft& draft),
              (override));
  MOCK_METHOD(Result<Operation>, Get, (OperationId id), (override));
  MOCK_METHOD(Result<std::vector<Operation>>, List,
              (const OperationFilter& filter), (override));
  MOCK_METHOD(Result<Operation>, Replace,
              (OperationId id, const OperationDraft& draft), (override));
  MOCK_METHOD(Status, Delete, (OperationId id), (override));
  MOCK_METHOD(Result<Operation>, Latest, (OperationType type), (override));
  MOCK_METHOD(Result<std::vector<CategoryId>>, RecentCategories,
              (OperationType type, int limit), (override));
  MOCK_METHOD(Result<std::vector<LabelId>>, RecentLabels, (int limit),
              (override));
  MOCK_METHOD(Result<std::int64_t>, SumMovements,
              (AccountId account_id,
               std::optional<std::chrono::year_month_day> up_to),
              (override));
  MOCK_METHOD(Result<LowestBalance>, FindLowestBalance,
              (AccountId account_id, std::chrono::year_month_day from,
               std::optional<std::chrono::year_month_day> before),
              (override));
  MOCK_METHOD(Result<std::vector<RefundedTotal>>, SumRefunds,
              (const std::vector<OperationId>& expense_ids), (override));
  MOCK_METHOD(Result<std::vector<CategorySum>>, SumByCategory,
              (const OperationFilter& filter), (override));
};

// --- Refunds (ADR-0022)

class RefundTest : public OperationServiceTest {
 protected:
  Category travel_ = AddCategory("Travel", CategoryKind::kExpense);
  // 100.00 EUR from Cash on 1 Nov.
  Operation ticket_ = Post(OperationDraft::Expense(
      Date(2026, 11, 1), cash_.id, food_.id, Eur(10000), "ticket"));

  Operation Post(const Result<OperationDraft>& draft) {
    return operation_service_.Post(draft.value()).value();
  }

  // A refund of the ticket, with everything but `change` as it should be.
  struct Refund {
    std::chrono::year_month_day date = Date(2026, 11, 8);
    AccountId account_id;
    CategoryId category_id;
    Money amount = Eur(4000);
    std::optional<OperationId> refund_of;
  };
  [[nodiscard]] Refund GoodRefund() const {
    return {
        .account_id = card_.id,
        .category_id = food_.id,
        .refund_of = ticket_.id,
    };
  }
  static OperationDraft Draft(const Refund& refund) {
    return OperationDraft::Refund(refund.date, refund.account_id,
                                  refund.category_id, refund.amount, "",
                                  refund.refund_of)
        .value();
  }

  // The ticket as an expense with these parts changed.
  [[nodiscard]] static OperationDraft Ticket(std::chrono::year_month_day date,
                                             AccountId account_id,
                                             CategoryId category_id,
                                             Money amount) {
    return OperationDraft::Expense(date, account_id, category_id, amount,
                                   "ticket")
        .value();
  }

  // The error code of a refused operation; nullopt if it was stored.
  static std::optional<ErrorCode> CodeOf(const Result<Operation>& result) {
    if (result.has_value()) {
      return std::nullopt;
    }
    return result.error().code;
  }
};

TEST_F(RefundTest, PostsARefundOfAnExpenseToAnyAccountInItsCurrency) {
  const OperationDraft draft = Draft(GoodRefund());

  const Result<Operation> refund = operation_service_.Post(draft);

  ASSERT_TRUE(refund.has_value()) << refund.error().message;
  EXPECT_EQ(operations_.Get(refund->id)->draft, draft);
  EXPECT_EQ(operations_.SumMovements(card_.id, std::nullopt), 4000);
}

TEST_F(RefundTest, PostsARefundWithoutALink) {
  Refund cashback = GoodRefund();
  cashback.refund_of = std::nullopt;
  cashback.category_id = travel_.id;
  cashback.date = Date(2020, 1, 1);

  EXPECT_TRUE(operation_service_.Post(Draft(cashback)).has_value());
}

TEST_F(RefundTest, RefundsOnTheSameDayAndPartialRefundsAreAllowed) {
  Refund same_day = GoodRefund();
  same_day.date = ticket_.draft.date();

  ASSERT_TRUE(operation_service_.Post(Draft(same_day)).has_value());
  EXPECT_TRUE(operation_service_.Post(Draft(GoodRefund())).has_value());
}

TEST_F(RefundTest, RefusesRefundsThatBreakTheLinkRules) {
  const Operation salary = Post(OperationDraft::Income(
      Date(2026, 11, 1), cash_.id, salary_.id, Eur(10000), ""));
  const Operation refund = Post(Draft(GoodRefund()));
  struct Case {
    const char* what;
    Refund refund;
    ErrorCode code;
  };
  const auto with = [&](auto change) {
    Refund changed = GoodRefund();
    change(changed);
    return changed;
  };
  const std::vector<Case> cases{
      {
          .what = "income category",
          .refund = with([&](Refund& r) {
            r.refund_of = std::nullopt;
            r.category_id = salary_.id;
          }),
          .code = ErrorCode::kRuleViolation,
      },
      {
          .what = "unknown original",
          .refund = with([](Refund& r) { r.refund_of = OperationId(999); }),
          .code = ErrorCode::kNotFound,
      },
      {
          .what = "original is an income",
          .refund = with([&](Refund& r) { r.refund_of = salary.id; }),
          .code = ErrorCode::kRuleViolation,
      },
      {
          .what = "original is a refund",
          .refund = with([&](Refund& r) { r.refund_of = refund.id; }),
          .code = ErrorCode::kRuleViolation,
      },
      {
          .what = "another currency",
          .refund = with([&](Refund& r) {
            r.account_id = dollars_.id;
            r.amount = Usd(4000);
          }),
          .code = ErrorCode::kRuleViolation,
      },
      {
          .what = "another category",
          .refund = with([&](Refund& r) { r.category_id = travel_.id; }),
          .code = ErrorCode::kRuleViolation,
      },
      {
          .what = "dated before the expense",
          .refund = with([](Refund& r) { r.date = Date(2026, 10, 31); }),
          .code = ErrorCode::kRuleViolation,
      },
  };

  for (const Case& c : cases) {
    EXPECT_EQ(CodeOf(operation_service_.Post(Draft(c.refund))), c.code)
        << c.what;
    // Update follows the same rules.
    EXPECT_EQ(CodeOf(operation_service_.Update(refund.id, Draft(c.refund))),
              c.code)
        << c.what;
  }
  EXPECT_EQ(operations_.size(), 3U);
}

TEST_F(RefundTest, AnExpenseWithRefundsCannotBeDeleted) {
  const Operation refund = Post(Draft(GoodRefund()));

  const Status refused = operation_service_.Delete(ticket_.id);

  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(refused.error().message,
            "this expense has refunds; delete them first");
  ASSERT_TRUE(operation_service_.Delete(refund.id));
  EXPECT_TRUE(operation_service_.Delete(ticket_.id));
}

TEST_F(RefundTest, AnExpenseWithRefundsKeepsItsTypeCurrencyAndEarlyDate) {
  Post(Draft(GoodRefund()));  // 8 Nov
  const std::vector<std::pair<const char*, OperationDraft>> cases{
      {
          "income",
          OperationDraft::Income(Date(2026, 11, 1), cash_.id, salary_.id,
                                 Eur(10000), "")
              .value(),
      },
      {
          "another currency",
          Ticket(Date(2026, 11, 1), dollars_.id, food_.id, Usd(10000)),
      },
      {
          "after its refund",
          Ticket(Date(2026, 11, 9), cash_.id, food_.id, Eur(10000)),
      },
  };

  for (const auto& [what, draft] : cases) {
    const Result<Operation> updated =
        operation_service_.Update(ticket_.id, draft);
    ASSERT_FALSE(updated.has_value()) << what;
    EXPECT_EQ(updated.error().code, ErrorCode::kRuleViolation) << what;
  }
  EXPECT_EQ(operations_.Get(ticket_.id), ticket_);
}

TEST_F(RefundTest, AnExpenseWithRefundsCanChangeWithinTheRules) {
  const Operation refund = Post(Draft(GoodRefund()));  // 8 Nov, Card, 40.00

  // Another account in its currency, the day of its refund, another amount
  // and another category: its refund follows the category.
  const Result<Operation> updated = operation_service_.Update(
      ticket_.id, Ticket(Date(2026, 11, 8), card_.id, travel_.id, Eur(3000)));

  ASSERT_TRUE(updated.has_value()) << updated.error().message;
  Refund moved = GoodRefund();
  moved.category_id = travel_.id;
  EXPECT_EQ(operations_.Get(refund.id)->draft, Draft(moved));
}

TEST_F(RefundTest, ARefundOnAnArchivedAccountFreezesTheCategory) {
  Post(Draft(GoodRefund()));  // on Card
  ASSERT_TRUE(account_service_.Archive(card_.id).has_value());

  const Result<Operation> recategorized = operation_service_.Update(
      ticket_.id, Ticket(Date(2026, 11, 1), cash_.id, travel_.id, Eur(10000)));
  const Result<Operation> other_amount = operation_service_.Update(
      ticket_.id, Ticket(Date(2026, 11, 1), cash_.id, food_.id, Eur(12000)));

  ASSERT_FALSE(recategorized.has_value());
  EXPECT_EQ(recategorized.error().code, ErrorCode::kRuleViolation);
  // The category stays: other changes are fine.
  EXPECT_TRUE(other_amount.has_value());
}

TEST_F(OperationServiceTest, NeverStoresAnOperationThatBreaksARule) {
  MockOperationRepository mock_operations;
  OperationService service(&accounts_, &categories_, &mock_operations,
                           &persons_, &labels_);
  const OperationDraft draft =
      OperationDraft::Expense(Date(2026, 10, 18), cash_.id, salary_.id,
                              Eur(100), "")
          .value();

  EXPECT_CALL(mock_operations, Add).Times(0);

  EXPECT_FALSE(service.Post(draft).has_value());
}

// --- Labels (ADR-0024)

TEST_F(OperationServiceTest, PostsAnOperationWithLabels) {
  const Label rome = label_service_.Create("Rome").value();
  OperationDraft draft = OperationDraft::Expense(Date(2026, 8, 3), cash_.id,
                                                 food_.id, Eur(1250), "")
                             .value();
  draft.SetLabels({rome.id});

  const Result<Operation> operation = operation_service_.Post(draft);

  ASSERT_TRUE(operation.has_value()) << operation.error().message;
  EXPECT_EQ(operations_.Get(operation->id)->draft.labels(),
            std::vector<LabelId>{rome.id});
}

TEST_F(OperationServiceTest, RejectsAnUnknownOrArchivedLabel) {
  const Label rome = label_service_.Create("Rome").value();
  ASSERT_TRUE(label_service_.Archive(rome.id));
  OperationDraft unknown = OperationDraft::Expense(Date(2026, 8, 3), cash_.id,
                                                   food_.id, Eur(1250), "")
                               .value();
  unknown.SetLabels({LabelId(999)});
  OperationDraft archived = unknown;
  archived.SetLabels({rome.id});

  const Result<Operation> posted_unknown = operation_service_.Post(unknown);
  const Result<Operation> posted_archived = operation_service_.Post(archived);

  ASSERT_FALSE(posted_unknown.has_value());
  EXPECT_EQ(posted_unknown.error().code, ErrorCode::kNotFound);
  ASSERT_FALSE(posted_archived.has_value());
  EXPECT_EQ(posted_archived.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(posted_archived.error().message,
            "label 'Rome' is archived; restore it to use it again");
  EXPECT_EQ(operations_.size(), 0U);
}

TEST_F(OperationServiceTest, AnOperationKeepsALabelArchivedLater) {
  const Label rome = label_service_.Create("Rome").value();
  const Label paris = label_service_.Create("Paris").value();
  OperationDraft draft = OperationDraft::Expense(Date(2026, 8, 3), cash_.id,
                                                 food_.id, Eur(1250), "")
                             .value();
  draft.SetLabels({rome.id});
  const Operation stored = operation_service_.Post(draft).value();
  ASSERT_TRUE(label_service_.Archive(rome.id));
  ASSERT_TRUE(label_service_.Archive(paris.id));

  // An old operation can still be edited with its archived label...
  OperationDraft edited = OperationDraft::Expense(Date(2026, 8, 3), cash_.id,
                                                  food_.id, Eur(1300), "fixed")
                              .value();
  edited.SetLabels({rome.id});
  const Result<Operation> updated =
      operation_service_.Update(stored.id, edited);
  ASSERT_TRUE(updated.has_value()) << updated.error().message;
  EXPECT_EQ(operations_.Get(stored.id)->draft, edited);

  // ...but it does not get another archived one.
  edited.SetLabels({rome.id, paris.id});
  const Result<Operation> with_paris =
      operation_service_.Update(stored.id, edited);
  ASSERT_FALSE(with_paris.has_value());
  EXPECT_EQ(with_paris.error().code, ErrorCode::kRuleViolation);
}

TEST_F(OperationServiceTest, ALinkedRefundKeepsItsExpensesArchivedLabels) {
  const Label rome = label_service_.Create("Rome").value();
  const Label old = label_service_.Create("Old").value();
  OperationDraft ticket = OperationDraft::Expense(Date(2026, 8, 1), cash_.id,
                                                  food_.id, Eur(9000), "ticket")
                              .value();
  ticket.SetLabels({rome.id});
  const Operation expense = operation_service_.Post(ticket).value();
  ASSERT_TRUE(label_service_.Archive(rome.id));
  ASSERT_TRUE(label_service_.Archive(old.id));
  OperationDraft refund =
      OperationDraft::Refund(Date(2026, 9, 1), cash_.id, food_.id, Eur(9000),
                             "", expense.id)
          .value();
  refund.SetLabels({rome.id});
  OperationDraft unlinked =
      OperationDraft::Refund(Date(2026, 9, 1), cash_.id, food_.id, Eur(100), "",
                             std::nullopt)
          .value();
  unlinked.SetLabels({rome.id});

  const Result<Operation> linked = operation_service_.Post(refund);
  ASSERT_TRUE(linked.has_value()) << linked.error().message;
  // Not without the link, and not another archived label.
  EXPECT_EQ(operation_service_.Post(unlinked).error().code,
            ErrorCode::kRuleViolation);
  refund.SetLabels({rome.id, old.id});
  EXPECT_EQ(operation_service_.Update(linked->id, refund).error().code,
            ErrorCode::kRuleViolation);
}

}  // namespace
}  // namespace mymoney::core::test

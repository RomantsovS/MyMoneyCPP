#include <chrono>

#include <QAbstractItemModelTester>
#include <QString>
#include <QVariant>
#include <QVariantList>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/test_util.h"
#include "ui/models/journal_model.h"
#include "ui/qt_print.h"
#include "ui/ui_test_base.h"

namespace mymoney::ui::test {
namespace {

// u"..."_s is a QString.
using Qt::Literals::StringLiterals::operator""_s;

using core::CategoryKind;
using core::OperationDraft;
using core::test::Date;
using core::test::Eur;
using core::test::kEur;

// The currency must exist before the fixture's accounts: a base class is
// constructed before the members of the class derived from it.
class WithEuro : public UiTest {
 protected:
  WithEuro() { AddCurrency(kEur); }
};

class JournalModelTest : public WithEuro {
 protected:
  void Post(const OperationDraft& draft) {
    ASSERT_TRUE(services_.operation_service()->Post(draft));
  }

  void Expense(std::chrono::year_month_day date, const core::Category& category,
               std::int64_t minor_units, std::string comment = "") {
    Post(OperationDraft::Expense(date, card_.id, category.id, Eur(minor_units),
                                 std::move(comment))
             .value());
  }

  [[nodiscard]] QString Data(int row, int role) const {
    return model_.data(model_.index(row), role).toString();
  }

  core::Account card_ = AddAccount("Card", kEur);
  core::Account cash_ = AddAccount("Cash", kEur);
  core::Category food_ = AddGroup("Food", CategoryKind::kExpense);
  core::Category cafe_ = AddCategory("Cafe", CategoryKind::kExpense, food_.id);
  core::Category taxi_ = AddCategory("Taxi", CategoryKind::kExpense);
  core::Category salary_ = AddCategory("Salary", CategoryKind::kIncome);

  // "Today" is Sunday, 25 October 2026.
  JournalModel model_{services_.accounts(),
                      services_.categories(),
                      services_.currencies(),
                      services_.operations(),
                      services_.persons(),
                      services_.labels(),
                      [] { return Date(2026, 10, 25); }};
  QAbstractItemModelTester tester_{
      &model_, QAbstractItemModelTester::FailureReportingMode::Fatal};
};

TEST_F(JournalModelTest, ShowsTheCurrentMonthNewestFirstByDay) {
  Expense(Date(2026, 9, 30), taxi_, 500);  // last month
  Expense(Date(2026, 10, 3), cafe_, 1250, "lunch");
  Post(OperationDraft::Income(Date(2026, 10, 24), card_.id, salary_.id,
                              Eur(300000), "")
           .value());
  Post(OperationDraft::Transfer(Date(2026, 10, 25), card_.id, Eur(20000),
                                cash_.id, Eur(20000), "ATM")
           .value());

  model_.reload();

  EXPECT_EQ(model_.monthTitle(), u"October 2026"_s);
  ASSERT_EQ(model_.rowCount({}), 3);
  EXPECT_EQ(Data(0, JournalModel::kDayTextRole), u"Today"_s);
  EXPECT_EQ(Data(0, JournalModel::kTitleRole), u"Card → Cash"_s);
  EXPECT_EQ(Data(0, JournalModel::kAccountRole), QString());
  EXPECT_EQ(Data(0, JournalModel::kAmountTextRole), u"200.00 EUR"_s);
  EXPECT_EQ(Data(0, JournalModel::kKindRole), u"transfer"_s);
  EXPECT_EQ(Data(0, JournalModel::kCommentRole), u"ATM"_s);
  EXPECT_EQ(Data(1, JournalModel::kDayTextRole), u"Yesterday"_s);
  EXPECT_EQ(Data(1, JournalModel::kTitleRole), u"Salary"_s);
  EXPECT_EQ(Data(1, JournalModel::kAmountTextRole), u"+3,000.00 EUR"_s);
  EXPECT_EQ(Data(2, JournalModel::kDayTextRole), u"Sat, 3 Oct"_s);
  EXPECT_EQ(Data(2, JournalModel::kAccountRole), u"Card"_s);
  EXPECT_EQ(Data(2, JournalModel::kAmountTextRole), u"-12.50 EUR"_s);

  model_.previousMonth();
  EXPECT_EQ(model_.monthTitle(), u"September 2026"_s);
  ASSERT_EQ(model_.rowCount({}), 1);
  EXPECT_EQ(Data(0, JournalModel::kTitleRole), u"Taxi"_s);
}

TEST_F(JournalModelTest, FiltersByAccountAndByCategoryOrGroup) {
  Expense(Date(2026, 10, 1), cafe_, 100);
  Expense(Date(2026, 10, 2), taxi_, 200);
  Post(OperationDraft::Transfer(Date(2026, 10, 3), card_.id, Eur(300), cash_.id,
                                Eur(300), "")
           .value());
  model_.reload();
  ASSERT_EQ(model_.rowCount({}), 3);

  model_.setCategoryId(food_.id.value());  // the group: its Cafe
  ASSERT_EQ(model_.rowCount({}), 1);
  EXPECT_EQ(Data(0, JournalModel::kTitleRole), u"Cafe"_s);
  EXPECT_EQ(model_.categoryName(), u"Food"_s);

  model_.setCategoryId(-1);
  model_.setAccountId(cash_.id.value());  // only the transfer touches Cash
  ASSERT_EQ(model_.rowCount({}), 1);
  EXPECT_EQ(Data(0, JournalModel::kKindRole), u"transfer"_s);
  EXPECT_EQ(model_.accountName(), u"Cash"_s);
}

// The Report tab's link (ADR-0025): a month with exactly these filters.
TEST_F(JournalModelTest, ShowsAMonthWithTheReportsFilters) {
  Expense(Date(2026, 9, 1), cafe_, 100);
  Expense(Date(2026, 9, 2), taxi_, 200);
  model_.setCommentText(u"lunch"_s);
  model_.setPersonId(7);

  model_.showMonth(2026, 9, card_.id.value(), food_.id.value(), -1);
  EXPECT_EQ(model_.monthTitle(), u"September 2026"_s);
  EXPECT_FALSE(model_.searching());
  EXPECT_EQ(model_.personId(), -1);
  EXPECT_EQ(model_.accountId(), card_.id.value());
  EXPECT_EQ(model_.categoryId(), food_.id.value());
  EXPECT_EQ(model_.labelId(), -1);
  ASSERT_EQ(model_.rowCount({}), 1);
  EXPECT_EQ(Data(0, JournalModel::kTitleRole), u"Cafe"_s);
}

TEST_F(JournalModelTest, CommentSearchCoversAllMonths) {
  Expense(Date(2024, 3, 1), cafe_, 100, "Coffee with Anna");
  Expense(Date(2026, 10, 2), cafe_, 200, "coffee");
  Expense(Date(2026, 10, 3), cafe_, 300, "tea");
  model_.reload();

  model_.setCommentText(u" COFFEE "_s);

  EXPECT_TRUE(model_.searching());
  EXPECT_FALSE(model_.truncated());
  ASSERT_EQ(model_.rowCount({}), 2);
  EXPECT_EQ(Data(0, JournalModel::kCommentRole), u"coffee"_s);
  // Another year: the day text has the year.
  EXPECT_EQ(Data(1, JournalModel::kDayTextRole), u"Fri, 1 Mar 2024"_s);

  model_.setCommentText(QString());
  EXPECT_FALSE(model_.searching());
  EXPECT_EQ(model_.rowCount({}), 2);  // October again
}

TEST_F(JournalModelTest, ASearchShowsAtMostTheLimit) {
  for (int i = 0; i <= JournalModel::kSearchLimit; ++i) {
    Expense(Date(2026, 10, 1), cafe_, 100, "x");
  }

  model_.setCommentText(u"x"_s);

  EXPECT_EQ(model_.rowCount({}), JournalModel::kSearchLimit);
  EXPECT_TRUE(model_.truncated());
}

TEST_F(JournalModelTest, AMonthIsNeverCut) {
  // The limit is for searches only: a busy month shows every operation.
  for (int i = 0; i <= JournalModel::kSearchLimit; ++i) {
    Expense(Date(2026, 10, 1), cafe_, 100);
  }

  model_.reload();

  EXPECT_EQ(model_.rowCount({}), JournalModel::kSearchLimit + 1);
  EXPECT_FALSE(model_.truncated());
}

TEST_F(JournalModelTest, OffersEveryAccountAndCategoryAsAFilter) {
  ASSERT_TRUE(services_.account_service()->Archive(cash_.id));
  model_.reload();

  const QVariantList accounts = model_.accountChoices();
  ASSERT_EQ(accounts.size(), 3);  // "any", Card, and the archived Cash
  EXPECT_EQ(accounts.at(0).toMap().value(u"id"_s).toLongLong(), -1);
  EXPECT_EQ(accounts.at(2).toMap().value(u"name"_s).toString(), u"Cash"_s);

  QStringList categories;
  for (const QVariant& choice : model_.categoryChoices()) {
    categories.append(choice.toMap().value(u"name"_s).toString());
  }
  EXPECT_EQ(categories, (QStringList{u"Any category"_s, u"Taxi"_s, u"Food"_s,
                                     u"    Cafe"_s, u"Salary"_s}));
}

// ADR-0022: a refund row and what came back of an expense.
TEST_F(JournalModelTest, ShowsRefundsAndHowMuchOfAnExpenseCameBack) {
  Expense(Date(2026, 10, 3), cafe_, 10000, "dinner");
  Expense(Date(2026, 10, 4), taxi_, 2000);
  // List() without a filter is oldest first.
  const core::OperationId dinner_id =
      services_.operations()->List({})->front().id;
  Post(OperationDraft::Refund(Date(2026, 10, 5), cash_.id, cafe_.id, Eur(6000),
                              "", dinner_id)
           .value());

  model_.reload();

  ASSERT_EQ(model_.rowCount({}), 3);
  EXPECT_EQ(Data(0, JournalModel::kTitleRole), u"Refund · Cafe"_s);
  EXPECT_EQ(Data(0, JournalModel::kAmountTextRole), u"+60.00 EUR"_s);
  EXPECT_EQ(Data(0, JournalModel::kKindRole), u"refund"_s);
  EXPECT_EQ(Data(0, JournalModel::kRefundNoteRole), QString());
  EXPECT_EQ(Data(1, JournalModel::kRefundNoteRole), QString());  // the taxi
  EXPECT_EQ(Data(2, JournalModel::kRefundNoteRole),
            u"Refunded 60.00 of 100.00"_s);
  EXPECT_FALSE(
      model_.data(model_.index(2), JournalModel::kOverRefundedRole).toBool());

  // More back than spent: the warning colour.
  Post(OperationDraft::Refund(Date(2026, 10, 6), card_.id, cafe_.id, Eur(5000),
                              "", dinner_id)
           .value());
  model_.reload();
  EXPECT_EQ(Data(3, JournalModel::kRefundNoteRole),
            u"Refunded 110.00 of 100.00"_s);
  EXPECT_TRUE(
      model_.data(model_.index(3), JournalModel::kOverRefundedRole).toBool());
}

// ADR-0023: people's accounts are named "Anna · EUR"; a joint expense shows
// the shares; the journal filters by person.
TEST_F(JournalModelTest, ShowsPeopleAndJointExpenses) {
  const core::Person anna = AddPerson("Anna");
  const core::Person boris = AddPerson("Boris");
  const core::Account anna_eur = DebtAccount(anna, kEur);
  const core::Account boris_eur = DebtAccount(boris, kEur);
  Post(OperationDraft::Expense(
           Date(2026, 10, 3), card_.id, cafe_.id, Eur(9000), "",
           {
               {.account_id = anna_eur.id, .amount = Eur(3000)},
               {.account_id = boris_eur.id, .amount = Eur(3000)},
           })
           .value());
  Post(OperationDraft::Transfer(Date(2026, 10, 4), anna_eur.id, Eur(3000),
                                cash_.id, Eur(3000), "")
           .value());
  Expense(Date(2026, 10, 5), taxi_, 2000);

  model_.reload();

  ASSERT_EQ(model_.rowCount({}), 3);
  EXPECT_EQ(Data(1, JournalModel::kTitleRole), u"Anna · EUR → Cash"_s);
  EXPECT_EQ(Data(2, JournalModel::kAccountRole), u"Card"_s);
  EXPECT_EQ(Data(2, JournalModel::kAmountTextRole), u"-90.00 EUR"_s);
  EXPECT_EQ(Data(2, JournalModel::kSharesNoteRole),
            u"your share 30.00 · Anna 30.00, Boris 30.00"_s);
  EXPECT_EQ(Data(0, JournalModel::kSharesNoteRole), QString());
  // People are a filter of their own, not accounts.
  EXPECT_EQ(model_.accountChoices().size(), 3);  // any, Card, Cash
  ASSERT_EQ(model_.personChoices().size(), 3);   // anyone, Anna, Boris

  model_.setPersonId(anna.id.value());

  EXPECT_EQ(model_.personName(), u"Anna"_s);
  ASSERT_EQ(model_.rowCount({}), 2);
  EXPECT_EQ(Data(0, JournalModel::kTitleRole), u"Anna · EUR → Cash"_s);
  EXPECT_EQ(Data(1, JournalModel::kTitleRole), u"Cafe"_s);
}

}  // namespace
}  // namespace mymoney::ui::test

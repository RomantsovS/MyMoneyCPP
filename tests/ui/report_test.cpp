#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include <QAbstractItemModelTester>
#include <QDate>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/strong_id.h"
#include "core/test_util.h"
#include "ui/models/report_model.h"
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
using core::test::kUsd;
using core::test::Usd;

// The currencies must exist before the fixture's accounts: a base class is
// constructed before the members of the class derived from it.
class WithEuroAndDollar : public UiTest {
 protected:
  WithEuroAndDollar() {
    AddCurrency(kEur);
    AddCurrency(kUsd);
  }
};

class ReportModelTest : public WithEuroAndDollar {
 protected:
  void Post(OperationDraft draft, std::vector<core::LabelId> labels = {}) {
    draft.SetLabels(std::move(labels));
    ASSERT_TRUE(services_.operation_service()->Post(draft));
  }

  void Expense(std::chrono::year_month_day date, const core::Account& account,
               const core::Category& category, core::Money amount) {
    Post(OperationDraft::Expense(date, account.id, category.id, amount, "")
             .value());
  }

  // One row as "depth name amount", "*" before a group's name.
  [[nodiscard]] QString RowText(int row) const {
    const QModelIndex index = model_.index(row);
    return u"%1 %2%3 %4"_s.arg(
        model_.data(index, ReportModel::kDepthRole).toString(),
        model_.data(index, ReportModel::kIsGroupRole).toBool() ? u"*"_s
                                                               : QString(),
        model_.data(index, ReportModel::kNameRole).toString(),
        model_.data(index, ReportModel::kAmountTextRole).toString());
  }

  [[nodiscard]] QStringList Rows() const {
    QStringList rows;
    for (int row = 0; row < model_.rowCount({}); ++row) {
      rows.append(RowText(row));
    }
    return rows;
  }

  core::Account card_ = AddAccount("Card", kEur);
  core::Account cash_ = AddAccount("Cash", kEur);
  core::Account dollars_ = AddAccount("Dollars", kUsd);
  core::Category food_ = AddGroup("Food", CategoryKind::kExpense);
  core::Category groceries_ =
      AddCategory("Groceries", CategoryKind::kExpense, food_.id);
  core::Category cafe_ = AddCategory("Cafe", CategoryKind::kExpense, food_.id);
  core::Category taxi_ = AddCategory("Taxi", CategoryKind::kExpense);
  core::Category salary_ = AddCategory("Salary", CategoryKind::kIncome);

  // "Today" is Sunday, 25 October 2026.
  ReportModel model_{
      services_.accounts(),       services_.categories(),
      services_.currencies(),     services_.labels(),
      services_.report_service(), [] { return Date(2026, 10, 25); }};
  QAbstractItemModelTester tester_{
      &model_, QAbstractItemModelTester::FailureReportingMode::Fatal};
};

TEST_F(ReportModelTest, ShowsTheMonthByCategoryWithTheNet) {
  Expense(Date(2026, 10, 2), card_, groceries_, Eur(3000));
  Expense(Date(2026, 10, 3), cash_, cafe_, Eur(1250));
  Expense(Date(2026, 10, 4), card_, taxi_, Eur(5000));
  Expense(Date(2026, 9, 30), card_, taxi_, Eur(700));  // last month
  Post(OperationDraft::Income(Date(2026, 10, 1), card_.id, salary_.id,
                              Eur(300000), "")
           .value());
  model_.reload();

  EXPECT_EQ(model_.periodTitle(), u"October 2026"_s);
  EXPECT_EQ(model_.currencies(), QStringList{u"EUR"_s});
  EXPECT_EQ(model_.currency(), u"EUR"_s);
  EXPECT_EQ(Rows(), (QStringList{
                        u"0 Expenses 92.50"_s,
                        u"1 Taxi 50.00"_s,
                        u"1 *Food 42.50"_s,
                        u"2 Groceries 30.00"_s,
                        u"2 Cafe 12.50"_s,
                        u"0 Income 3,000.00"_s,
                        u"1 Salary 3,000.00"_s,
                    }));
  EXPECT_EQ(model_.data(model_.index(2), ReportModel::kCategoryIdRole),
            QVariant::fromValue(food_.id.value()));
  EXPECT_EQ(model_.data(model_.index(0), ReportModel::kSectionRole),
            QVariant(u"expenses"_s));
  EXPECT_EQ(model_.netText(), u"+2,907.50 EUR"_s);
  EXPECT_EQ(model_.netSign(), 1);
  EXPECT_TRUE(model_.canOpenJournal());

  model_.previous();
  EXPECT_EQ(model_.periodTitle(), u"September 2026"_s);
  EXPECT_EQ(Rows(), (QStringList{u"0 Expenses 7.00"_s, u"1 Taxi 7.00"_s}));
  EXPECT_EQ(model_.netText(), u"-7.00 EUR"_s);
  EXPECT_EQ(model_.netSign(), -1);

  model_.previous();
  EXPECT_EQ(model_.rowCount({}), 0);
  EXPECT_TRUE(model_.currencies().isEmpty());
  EXPECT_EQ(model_.netText(), QString());
}

TEST_F(ReportModelTest, ShowsAYearOrARange) {
  Expense(Date(2026, 1, 15), card_, taxi_, Eur(100));
  Expense(Date(2026, 10, 2), card_, taxi_, Eur(200));
  Expense(Date(2025, 12, 31), card_, taxi_, Eur(400));

  model_.setYearMode(true);
  EXPECT_EQ(model_.periodTitle(), u"2026"_s);
  EXPECT_EQ(model_.fromDate(), QDate(2026, 1, 1));
  EXPECT_EQ(model_.toDate(), QDate(2026, 12, 31));
  EXPECT_FALSE(model_.canOpenJournal());
  EXPECT_EQ(Rows(), (QStringList{u"0 Expenses 3.00"_s, u"1 Taxi 3.00"_s}));
  model_.previous();
  EXPECT_EQ(model_.periodTitle(), u"2025"_s);
  EXPECT_EQ(Rows(), (QStringList{u"0 Expenses 4.00"_s, u"1 Taxi 4.00"_s}));
  model_.next();
  model_.setYearMode(false);  // back to the month the year started from
  EXPECT_EQ(model_.periodTitle(), u"October 2026"_s);

  // Given the wrong way round, the dates are swapped.
  model_.setRange(QDate(2026, 1, 15), QDate(2025, 12, 31));
  EXPECT_TRUE(model_.rangeSet());
  EXPECT_FALSE(model_.canOpenJournal());
  EXPECT_EQ(model_.periodTitle(), u"31 Dec 2025 – 15 Jan 2026"_s);
  EXPECT_EQ(Rows(), (QStringList{u"0 Expenses 5.00"_s, u"1 Taxi 5.00"_s}));
  EXPECT_EQ(model_.fromParts(), (QVariantList{2025, 12, 31}));
  EXPECT_EQ(model_.toText(), u"1/15/26"_s);
  model_.setRangeTo(2026, 1, 14);  // one end; the other stays
  EXPECT_EQ(model_.fromDate(), QDate(2025, 12, 31));
  EXPECT_EQ(model_.toDate(), QDate(2026, 1, 14));
  model_.clearRange();
  EXPECT_FALSE(model_.rangeSet());
  EXPECT_EQ(Rows(), (QStringList{u"0 Expenses 2.00"_s, u"1 Taxi 2.00"_s}));
}

// The display currency first; a currency the user picks is kept, also over
// periods without it.
TEST_F(ReportModelTest, ShowsOneCurrencyAtATime) {
  Expense(Date(2026, 10, 2), card_, taxi_, Eur(100));
  Expense(Date(2026, 10, 3), dollars_, taxi_, Usd(250));
  Expense(Date(2026, 9, 3), card_, taxi_, Eur(300));

  model_.reload();
  EXPECT_EQ(model_.currencies(), (QStringList{u"EUR"_s, u"USD"_s}));
  EXPECT_EQ(model_.currency(), u"EUR"_s);  // the first by code
  model_.setDisplayCurrency(u"USD"_s);
  EXPECT_EQ(model_.currency(), u"USD"_s);
  EXPECT_EQ(model_.netText(), u"-2.50 USD"_s);

  model_.setDisplayCurrency(u"EUR"_s);
  model_.setCurrency(u"USD"_s);
  EXPECT_EQ(model_.currency(), u"USD"_s);
  model_.previous();  // September has only euros
  EXPECT_EQ(model_.currency(), u"EUR"_s);
  model_.next();
  EXPECT_EQ(model_.currency(), u"USD"_s);
}

TEST_F(ReportModelTest, FiltersByAccountCategoryAndLabel) {
  const core::Label trip = services_.label_service()->Create("Trip").value();
  Post(OperationDraft::Expense(Date(2026, 10, 2), card_.id, groceries_.id,
                               Eur(1000), "")
           .value(),
       {trip.id});
  Expense(Date(2026, 10, 3), cash_, cafe_, Eur(2000));
  Expense(Date(2026, 10, 4), card_, taxi_, Eur(4000));
  model_.reload();

  model_.setAccountId(cash_.id.value());
  EXPECT_EQ(model_.accountName(), u"Cash"_s);
  EXPECT_EQ(Rows(), (QStringList{u"0 Expenses 20.00"_s, u"1 *Food 20.00"_s,
                                 u"2 Cafe 20.00"_s}));
  model_.setAccountId(-1);

  model_.setCategoryId(food_.id.value());
  EXPECT_EQ(model_.categoryName(), u"Food"_s);
  EXPECT_EQ(Rows(), (QStringList{u"0 Expenses 30.00"_s, u"1 *Food 30.00"_s,
                                 u"2 Cafe 20.00"_s, u"2 Groceries 10.00"_s}));
  model_.setCategoryId(-1);

  model_.setLabelId(trip.id.value());
  EXPECT_EQ(model_.labelName(), u"Trip"_s);
  EXPECT_EQ(Rows(), (QStringList{u"0 Expenses 10.00"_s, u"1 *Food 10.00"_s,
                                 u"2 Groceries 10.00"_s}));

  // Own accounts only; every category and group; every label.
  EXPECT_EQ(model_.accountChoices().size(), 4);  // any, Card, Cash, Dollars
  EXPECT_EQ(model_.categoryChoices().size(), 6);
  EXPECT_EQ(model_.labelChoices().size(), 2);
}

}  // namespace
}  // namespace mymoney::ui::test

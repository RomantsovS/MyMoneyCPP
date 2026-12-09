#include <string>
#include <utility>

#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QString>
#include <QStringList>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/currency_code.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/test_util.h"
#include "ui/controllers/person_editor.h"
#include "ui/models/people_model.h"
#include "ui/qt_print.h"
#include "ui/ui_test_base.h"

namespace mymoney::ui::test {
namespace {

// u"..."_s is a QString.
using Qt::Literals::StringLiterals::operator""_s;

using core::OperationDraft;
using core::test::Date;
using core::test::Eur;
using core::test::kEur;
using core::test::kUsd;
using core::test::Usd;

// The currencies must exist before the fixture's accounts: a base class is
// constructed before the members of the class derived from it.
class WithCurrencies : public UiTest {
 protected:
  WithCurrencies() {
    AddCurrency(kEur);
    AddCurrency(kUsd);
  }

  // An account that may go below zero: lending never stops for a warning.
  core::Account AddCreditAccount(std::string name,
                                 core::CurrencyCode currency) {
    core::Account account = AddAccount(std::move(name), currency);
    EXPECT_TRUE(
        services_.account_service()->SetAllowNegative(account.id, true));
    return account;
  }
};

// The People tab (ADR-0023); 1 USD = 0.92 EUR.
class PeopleModelTest : public WithCurrencies {
 protected:
  PeopleModelTest() {
    EXPECT_TRUE(services_.rate_service()->SetManualRate({
        .currency = kUsd,
        .quote = kEur,
        .date = Date(2026, 10, 20),
        .units = 1,
        .value = 92'000'000,
    }));
  }

  // A transfer from `from` to `to` of `amount` (one currency).
  void Transfer(const core::Account& from, const core::Account& to,
                const core::Money& amount) {
    ASSERT_TRUE(services_.operation_service()->Post(
        OperationDraft::Transfer(Date(2026, 10, 21), from.id, amount, to.id,
                                 amount, "")
            .value()));
  }

  [[nodiscard]] QStringList Debts(int row) const {
    return model_.data(model_.index(row), PeopleModel::kDebtsRole)
        .toStringList();
  }

  core::Account card_ = AddCreditAccount("Card", kEur);
  core::Account dollars_ = AddCreditAccount("Dollars", kUsd);
  PeopleModel model_{services_.persons(),
                     services_.accounts(),
                     services_.currencies(),
                     services_.balance_service(),
                     services_.conversion_service(),
                     [] { return Date(2026, 10, 25); }};
  QAbstractItemModelTester tester_{
      &model_, QAbstractItemModelTester::FailureReportingMode::Fatal};
};

TEST_F(PeopleModelTest, ShowsDebtsPerCurrencyAndTheTotals) {
  const core::Person anna = AddPerson("Anna");
  const core::Person boris = AddPerson("Boris");
  AddPerson("Cleo");  // no debts
  // You lent Anna 30.00 EUR and 10.00 USD; Boris lent you 12.00 EUR.
  Transfer(card_, DebtAccount(anna, kEur), Eur(3000));
  Transfer(dollars_, DebtAccount(anna, kUsd), Usd(1000));
  Transfer(DebtAccount(boris, kEur), card_, Eur(1200));
  model_.setDisplayCurrency(u"EUR"_s);

  ASSERT_EQ(model_.rowCount({}), 3);
  EXPECT_EQ(model_.data(model_.index(0), PeopleModel::kNameRole).toString(),
            u"Anna"_s);
  EXPECT_EQ(Debts(0),
            QStringList({u"owes you 30.00 EUR"_s, u"owes you 10.00 USD"_s}));
  EXPECT_TRUE(model_.data(model_.index(0), PeopleModel::kOwesYouRole).toBool());
  EXPECT_EQ(Debts(1), QStringList({u"you owe 12.00 EUR"_s}));
  EXPECT_FALSE(
      model_.data(model_.index(1), PeopleModel::kOwesYouRole).toBool());
  EXPECT_TRUE(Debts(2).isEmpty());
  // 30.00 EUR + 10.00 USD * 0.92.
  EXPECT_EQ(model_.owedToYou(), u"≈ 39.20 EUR"_s);
  EXPECT_EQ(model_.youOwe(), u"12.00 EUR"_s);
  EXPECT_EQ(model_.totalsNote(), QString());
}

TEST_F(PeopleModelTest, ArchivedPeopleOnlyOnRequest) {
  const core::Person anna = AddPerson("Anna");
  ASSERT_TRUE(services_.person_service()->Archive(anna.id));
  model_.reload();
  EXPECT_EQ(model_.rowCount({}), 0);

  model_.setShowArchived(true);

  ASSERT_EQ(model_.rowCount({}), 1);
  EXPECT_TRUE(
      model_.data(model_.index(0), PeopleModel::kArchivedRole).toBool());
}

class PersonEditorTest : public UiTest {
 protected:
  PersonEditorTest() { AddCurrency(kEur); }

  PersonEditor editor_{services_.persons(), services_.person_service()};
  QSignalSpy saved_{&editor_, &PersonEditor::saved};
};

TEST_F(PersonEditorTest, AddsRenamesAndArchives) {
  editor_.startNew();
  EXPECT_TRUE(editor_.isNew());
  EXPECT_FALSE(editor_.valid());
  editor_.setName(u"Anna "_s);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();
  const core::Person anna = services_.persons()->List().value().front();
  EXPECT_EQ(anna.name, "Anna");

  ASSERT_TRUE(editor_.load(anna.id.value()));
  editor_.setName(u"Anna K."_s);
  editor_.setArchived(true);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  const core::Person stored = services_.persons()->Get(anna.id).value();
  EXPECT_EQ(stored.name, "Anna K.");
  EXPECT_TRUE(stored.archived);
  EXPECT_EQ(saved_.count(), 2);
}

TEST_F(PersonEditorTest, APersonWithDebtsIsNotArchived) {
  const core::Account card = AddAccount("Card", kEur);
  AddIncome(card, 5000);
  const core::Person anna = AddPerson("Anna");
  ASSERT_TRUE(services_.operation_service()->Post(
      OperationDraft::Transfer(Date(2026, 10, 2), card.id, Eur(1000),
                               DebtAccount(anna, kEur).id, Eur(1000), "")
          .value()));

  ASSERT_TRUE(editor_.load(anna.id.value()));
  editor_.setArchived(true);

  EXPECT_FALSE(editor_.save());
  EXPECT_FALSE(editor_.errorText().isEmpty());
  EXPECT_FALSE(services_.persons()->Get(anna.id).value().archived);
  EXPECT_EQ(saved_.count(), 0);
}

}  // namespace
}  // namespace mymoney::ui::test

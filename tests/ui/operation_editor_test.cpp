#include "ui/controllers/operation_editor.h"

#include <optional>
#include <string>
#include <utility>

#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/currency_code.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/test_util.h"
#include "ui/qt_print.h"
#include "ui/ui_test_base.h"

namespace mymoney::ui::test {
namespace {

// u"..."_s is a QString.
using Qt::Literals::StringLiterals::operator""_s;

using core::CategoryKind;
using core::test::Date;
using core::test::Eur;
using core::test::kEur;
using core::test::kUsd;

class OperationEditorTest : public UiTest {
 protected:
  OperationEditorTest() {
    AddCurrency(kEur);
    AddCurrency(kUsd);
  }

  [[nodiscard]] std::int64_t Balance(const core::Account& account) {
    return services_.balance_service()
        ->GetBalance(account.id)
        .value()
        .minor_units();
  }

  // An account that may go below zero (ADR-0021): saving from it never
  // stops for a warning.
  core::Account AddCreditAccount(std::string name,
                                 core::CurrencyCode currency) {
    core::Account account = AddAccount(std::move(name), currency);
    EXPECT_TRUE(
        services_.account_service()->SetAllowNegative(account.id, true));
    account.allow_negative = true;
    return account;
  }

  // The rate of USD on 2026-10-20: 1 USD = 0.92 EUR, so 1 EUR = 1.08696 USD
  // (6 significant digits).
  void AddUsdRate() {
    ASSERT_TRUE(services_.rate_service()->SetManualRate({
        .currency = kUsd,
        .quote = kEur,
        .date = Date(2026, 10, 20),
        .units = 1,
        .value = 92'000'000,
    }));
  }

  // An expense entered outside the editor, e.g. with the CLI.
  void PostExpense(const core::Account& account,
                   const core::Category& category) {
    ASSERT_TRUE(services_.operation_service()->Post(
        core::OperationDraft::Expense(Date(2026, 10, 20), account.id,
                                      category.id, Eur(100), "")
            .value()));
  }

  OperationEditor editor_{
      {
          .accounts = services_.accounts(),
          .categories = services_.categories(),
          .currencies = services_.currencies(),
          .operations = services_.operations(),
          .operation_service = services_.operation_service(),
          .balance_service = services_.balance_service(),
          .conversion_service = services_.conversion_service(),
          .refund_service = services_.refund_service(),
          .persons = services_.persons(),
          .debt_service = services_.debt_service(),
          .labels = services_.labels(),
          .label_service = services_.label_service(),
      },
      [] { return Date(2026, 10, 25); }};
  QSignalSpy saved_{&editor_, &OperationEditor::saved};
};

TEST_F(OperationEditorTest, WithoutHistoryStartsWithTheFirstActiveAccount) {
  const core::Account old_card = AddAccount("Old card", kEur);
  ASSERT_TRUE(services_.account_service()->Archive(old_card.id));
  AddAccount("Card", kEur);

  editor_.startNew();

  EXPECT_EQ(editor_.type(), u"expense"_s);
  EXPECT_EQ(editor_.accountName(), u"Card"_s);
  EXPECT_EQ(editor_.currencyCode(), u"EUR"_s);
  EXPECT_EQ(editor_.categoryId(), -1);
  EXPECT_TRUE(editor_.isToday());
  EXPECT_TRUE(editor_.recentCategories().isEmpty());
  EXPECT_FALSE(editor_.valid());
}

TEST_F(OperationEditorTest, AddsAnExpense) {
  const core::Account card = AddCreditAccount("Card", kEur);
  const core::Category food = AddCategory("Food", CategoryKind::kExpense);
  editor_.startNew();

  editor_.setAmountText(u"12,50"_s);  // a Russian keyboard's decimal comma
  editor_.chooseCategory(food.id.value());
  editor_.setComment(u" lunch "_s);
  ASSERT_TRUE(editor_.valid());
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  EXPECT_EQ(saved_.count(), 1);
  EXPECT_EQ(editor_.savedText(), u"Expense 12.50 EUR saved"_s);
  EXPECT_EQ(Balance(card), -1250);
  const core::Operation stored =
      services_.operations()->Latest(core::OperationType::kExpense).value();
  EXPECT_EQ(stored.draft.date(), Date(2026, 10, 25));
  EXPECT_EQ(stored.draft.comment(), "lunch");
}

TEST_F(OperationEditorTest, PrefillsFromTheLatestOperation) {
  AddAccount("Card", kEur);
  const core::Account cash = AddAccount("Cash", kEur);
  const core::Category food = AddCategory("Food", CategoryKind::kExpense);
  const core::Category taxi = AddCategory("Taxi", CategoryKind::kExpense);
  PostExpense(cash, taxi);
  PostExpense(cash, food);

  editor_.startNew();

  EXPECT_EQ(editor_.accountId(), cash.id.value());
  // The recent categories, newest first; still none chosen.
  const QVariantList recent = editor_.recentCategories();
  ASSERT_EQ(recent.size(), 2);
  EXPECT_EQ(recent.at(0).toMap().value(u"name"_s).toString(), u"Food"_s);
  EXPECT_EQ(recent.at(0).toMap().value(u"categoryId"_s).toLongLong(),
            food.id.value());
  EXPECT_EQ(recent.at(1).toMap().value(u"name"_s).toString(), u"Taxi"_s);
  EXPECT_EQ(editor_.categoryId(), -1);
}

TEST_F(OperationEditorTest, AnArchivedLatestAccountIsNotPrefilled) {
  const core::Account card = AddAccount("Card", kEur);
  const core::Account cash = AddAccount("Cash", kEur);
  PostExpense(cash, AddCategory("Food", CategoryKind::kExpense));
  ASSERT_TRUE(services_.account_service()->Archive(cash.id));

  editor_.startNew();

  EXPECT_EQ(editor_.accountId(), card.id.value());
}

TEST_F(OperationEditorTest, OnlyCategoriesOfTheRightKind) {
  AddAccount("Card", kEur);
  const core::Category bills = AddGroup("Bills", CategoryKind::kExpense);
  const core::Category rent =
      AddCategory("Rent", CategoryKind::kExpense, bills.id);
  const core::Category salary = AddCategory("Salary", CategoryKind::kIncome);
  editor_.startNew();

  editor_.chooseCategory(bills.id.value());  // a group (ADR-0015)
  EXPECT_EQ(editor_.categoryId(), -1);
  editor_.chooseCategory(salary.id.value());  // income, not expense
  EXPECT_EQ(editor_.categoryId(), -1);
  editor_.chooseCategory(rent.id.value());
  EXPECT_EQ(editor_.categoryName(), u"Rent"_s);

  // Another type: the category no longer fits and is cleared.
  editor_.setType(u"income"_s);
  EXPECT_EQ(editor_.categoryId(), -1);
  editor_.chooseCategory(salary.id.value());
  EXPECT_EQ(editor_.categoryName(), u"Salary"_s);
}

TEST_F(OperationEditorTest, RejectsAmountsThatAreNotPositiveNumbers) {
  AddAccount("Card", kEur);
  const core::Category food = AddCategory("Food", CategoryKind::kExpense);
  editor_.startNew();
  editor_.chooseCategory(food.id.value());

  for (const QString& text :
       {u""_s, u"abc"_s, u"-5"_s, u"0"_s, u"12.345"_s, u"1 000"_s}) {
    editor_.setAmountText(text);
    EXPECT_FALSE(editor_.valid()) << text.toStdString();
  }
  EXPECT_FALSE(editor_.save());
  EXPECT_FALSE(editor_.errorText().isEmpty());
  EXPECT_EQ(saved_.count(), 0);

  editor_.setAmountText(u" 7 "_s);
  EXPECT_TRUE(editor_.valid());
}

TEST_F(OperationEditorTest, TransferInOneCurrency) {
  const core::Account card = AddCreditAccount("Card", kEur);
  const core::Account cash = AddAccount("Cash", kEur);
  editor_.startNew();

  editor_.setType(u"transfer"_s);
  EXPECT_EQ(editor_.accountId(), card.id.value());
  EXPECT_EQ(editor_.toAccountId(), cash.id.value());  // the other account
  EXPECT_FALSE(editor_.needsAmountIn());
  editor_.setAmountText(u"200"_s);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  EXPECT_EQ(editor_.savedText(), u"Transfer 200.00 EUR saved"_s);
  EXPECT_EQ(Balance(card), -20000);
  EXPECT_EQ(Balance(cash), 20000);
}

TEST_F(OperationEditorTest, TransferBetweenCurrenciesNeedsTheAmountReceived) {
  const core::Account card = AddCreditAccount("Card", kEur);
  const core::Account dollars = AddAccount("Dollars", kUsd);
  editor_.startNew();
  editor_.setType(u"transfer"_s);
  editor_.setAmountText(u"100"_s);

  ASSERT_TRUE(editor_.needsAmountIn());
  EXPECT_EQ(editor_.toCurrencyCode(), u"USD"_s);
  EXPECT_FALSE(editor_.valid());
  editor_.setAmountInText(u"108.50"_s);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  EXPECT_EQ(Balance(card), -10000);
  EXPECT_EQ(Balance(dollars), 10850);
}

// The amount, the amount received and the rate are linked (ADR-0021): the two
// edited last are kept, the third is calculated.
TEST_F(OperationEditorTest, LinksTheAmountsAndTheRate) {
  const core::Account card = AddCreditAccount("Card", kEur);
  const core::Account dollars = AddAccount("Dollars", kUsd);
  editor_.startNew();
  editor_.setType(u"transfer"_s);
  ASSERT_TRUE(editor_.needsAmountIn());
  EXPECT_EQ(editor_.rateText(), u""_s);  // no rates stored: no market rate
  EXPECT_FALSE(editor_.isMarketRate());

  editor_.setAmountText(u"100"_s);
  editor_.setRateText(u"1,085"_s);
  EXPECT_EQ(editor_.amountInText(), u"108.50"_s);
  EXPECT_EQ(editor_.calculatedField(), u"amountIn"_s);
  EXPECT_TRUE(editor_.valid());

  // Flipping shows the inverse rate; the amounts stay.
  editor_.flipRate();
  EXPECT_TRUE(editor_.rateInverted());
  EXPECT_EQ(editor_.rateText(), u"0.921659"_s);
  EXPECT_EQ(editor_.amountInText(), u"108.50"_s);

  // Now the rate and the amount received are the two edited last.
  editor_.setAmountInText(u"110"_s);
  EXPECT_EQ(editor_.calculatedField(), u"amount"_s);
  EXPECT_EQ(editor_.amountText(), u"101.38"_s);  // 110 / 1.085, rounded
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  EXPECT_EQ(Balance(card), -10138);
  EXPECT_EQ(Balance(dollars), 11000);
}

TEST_F(OperationEditorTest, StartsWithTheMarketRateOfTheDate) {
  AddAccount("Card", kEur);
  AddAccount("Dollars", kUsd);
  AddUsdRate();
  editor_.startNew();
  editor_.setType(u"transfer"_s);

  EXPECT_EQ(editor_.rateText(), u"1.08696"_s);
  EXPECT_TRUE(editor_.isMarketRate());
  EXPECT_FALSE(editor_.rateInverted());
  editor_.setAmountText(u"100"_s);
  EXPECT_EQ(editor_.amountInText(), u"108.70"_s);  // 108.696, rounded
  EXPECT_EQ(editor_.calculatedField(), u"amountIn"_s);

  // No rate on or before this date: nothing to calculate with.
  editor_.setDate(2026, 10, 1);
  EXPECT_EQ(editor_.rateText(), u""_s);
  EXPECT_EQ(editor_.amountInText(), u""_s);
  EXPECT_FALSE(editor_.valid());
  editor_.setToday();
  EXPECT_EQ(editor_.amountInText(), u"108.70"_s);
}

TEST_F(OperationEditorTest, OneCurrencyAgainKeepsTheAmountShown) {
  AddAccount("Card", kEur);
  const core::Account cash = AddAccount("Cash", kEur);
  const core::Account dollars = AddAccount("Dollars", kUsd);
  editor_.startNew();
  editor_.setType(u"transfer"_s);
  editor_.chooseToAccount(dollars.id.value());
  editor_.setAmountInText(u"108.50"_s);
  editor_.setRateText(u"1.085"_s);
  ASSERT_EQ(editor_.amountText(), u"100.00"_s);  // calculated

  editor_.chooseToAccount(cash.id.value());
  EXPECT_FALSE(editor_.needsAmountIn());
  EXPECT_EQ(editor_.amountText(), u"100.00"_s);
  EXPECT_EQ(editor_.rateText(), u""_s);
  EXPECT_EQ(editor_.calculatedField(), u""_s);
  EXPECT_TRUE(editor_.valid());

  // Back to another currency: a typed amount stays, the rest starts again.
  editor_.setAmountText(u"50"_s);
  editor_.chooseToAccount(dollars.id.value());
  EXPECT_EQ(editor_.amountText(), u"50"_s);
  EXPECT_EQ(editor_.amountInText(), u""_s);
}

TEST_F(OperationEditorTest, ATransferNeedsTwoDifferentAccounts) {
  const core::Account card = AddAccount("Card", kEur);
  editor_.startNew();
  editor_.setType(u"transfer"_s);
  editor_.setAmountText(u"5"_s);

  EXPECT_EQ(editor_.toAccountId(), -1);  // there is no second account
  EXPECT_FALSE(editor_.valid());
  editor_.chooseToAccount(card.id.value());
  EXPECT_FALSE(editor_.valid());
}

TEST_F(OperationEditorTest, KeepsTheUsersAccountWhenTheTypeChanges) {
  AddAccount("Card", kEur);
  const core::Account cash = AddAccount("Cash", kEur);
  editor_.startNew();

  editor_.chooseAccount(cash.id.value());
  editor_.setType(u"income"_s);

  EXPECT_EQ(editor_.accountId(), cash.id.value());
}

TEST_F(OperationEditorTest, Dates) {
  AddAccount("Card", kEur);
  editor_.startNew();

  editor_.setYesterday();
  EXPECT_TRUE(editor_.isYesterday());
  EXPECT_FALSE(editor_.isToday());
  EXPECT_EQ(editor_.day(), 24);

  editor_.setDate(2026, 2, 30);  // no such day: ignored
  EXPECT_EQ(editor_.month(), 10);

  editor_.setDate(2026, 3, 1);
  EXPECT_EQ(editor_.year(), 2026);
  EXPECT_EQ(editor_.month(), 3);
  EXPECT_EQ(editor_.day(), 1);
  EXPECT_FALSE(editor_.isToday() || editor_.isYesterday());
  EXPECT_EQ(editor_.dateText(), u"3/1/26"_s);  // the test locale: en_US

  editor_.setToday();
  EXPECT_TRUE(editor_.isToday());
}

// --- Editing and deleting (ADR-0019)

TEST_F(OperationEditorTest, LoadsAnOperationForEditing) {
  AddAccount("Card", kEur);
  const core::Account cash = AddAccount("Cash", kEur);
  const core::Category food = AddCategory("Food", CategoryKind::kExpense);
  const core::Operation stored =
      services_.operation_service()
          ->Post(core::OperationDraft::Expense(Date(2026, 10, 20), cash.id,
                                               food.id, Eur(123450), "lunch")
                     .value())
          .value();

  ASSERT_TRUE(editor_.load(stored.id.value()));

  EXPECT_TRUE(editor_.isEditing());
  EXPECT_EQ(editor_.type(), u"expense"_s);
  EXPECT_EQ(editor_.amountText(), u"1234.50"_s);  // as typed: no grouping
  EXPECT_EQ(editor_.accountId(), cash.id.value());
  EXPECT_EQ(editor_.categoryName(), u"Food"_s);
  EXPECT_EQ(editor_.day(), 20);
  EXPECT_EQ(editor_.comment(), u"lunch"_s);
  EXPECT_TRUE(editor_.valid());
  // The type of an edited operation is fixed.
  editor_.setType(u"income"_s);
  EXPECT_EQ(editor_.type(), u"expense"_s);
}

TEST_F(OperationEditorTest, SavesChangesInPlace) {
  const core::Account card = AddCreditAccount("Card", kEur);
  const core::Category food = AddCategory("Food", CategoryKind::kExpense);
  PostExpense(card, food);  // 1.00 EUR
  const core::Operation stored =
      services_.operations()->Latest(core::OperationType::kExpense).value();
  ASSERT_TRUE(editor_.load(stored.id.value()));

  editor_.setAmountText(u"7,50"_s);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  EXPECT_EQ(saved_.count(), 1);
  EXPECT_EQ(editor_.savedText(), u"Expense 7.50 EUR saved"_s);
  EXPECT_EQ(Balance(card), -750);
  EXPECT_EQ(services_.operations()->List({})->size(), 1U);  // not a new one
}

TEST_F(OperationEditorTest, EditsATransferBetweenCurrencies) {
  const core::Account card = AddAccount("Card", kEur);
  const core::Account dollars = AddAccount("Dollars", kUsd);
  const core::Operation stored =
      services_.operation_service()
          ->Post(core::OperationDraft::Transfer(Date(2026, 10, 20), card.id,
                                                Eur(10000), dollars.id,
                                                core::test::Usd(10850), "")
                     .value())
          .value();

  ASSERT_TRUE(editor_.load(stored.id.value()));
  EXPECT_TRUE(editor_.needsAmountIn());
  EXPECT_EQ(editor_.amountInText(), u"108.50"_s);
  editor_.setAmountInText(u"109"_s);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  EXPECT_EQ(Balance(dollars), 10900);
}

TEST_F(OperationEditorTest, EditingATransferKeepsBothAmounts) {
  const core::Account card = AddAccount("Card", kEur);
  const core::Account dollars = AddAccount("Dollars", kUsd);
  AddUsdRate();
  const core::Operation stored =
      services_.operation_service()
          ->Post(core::OperationDraft::Transfer(Date(2026, 10, 20), card.id,
                                                Eur(10000), dollars.id,
                                                core::test::Usd(10850), "")
                     .value())
          .value();

  ASSERT_TRUE(editor_.load(stored.id.value()));

  // The rate of the stored amounts, not the market rate.
  EXPECT_EQ(editor_.amountText(), u"100.00"_s);
  EXPECT_EQ(editor_.amountInText(), u"108.50"_s);
  EXPECT_EQ(editor_.rateText(), u"1.085"_s);
  EXPECT_EQ(editor_.calculatedField(), u"rate"_s);
  EXPECT_FALSE(editor_.isMarketRate());
}

// --- The balance check (ADR-0021)

TEST_F(OperationEditorTest, AsksBeforeSavingBelowZero) {
  const core::Account card = AddAccount("Card", kEur);
  const core::Category food = AddCategory("Food", CategoryKind::kExpense);
  editor_.startNew();
  editor_.setAmountText(u"12.50"_s);
  editor_.chooseCategory(food.id.value());

  EXPECT_FALSE(editor_.save());
  EXPECT_EQ(editor_.warningText(),
            u"Card goes below zero: -12.50 EUR on 10/25/26."_s);
  EXPECT_EQ(editor_.errorText(), u""_s);
  EXPECT_EQ(saved_.count(), 0);
  EXPECT_EQ(Balance(card), 0);  // nothing saved

  ASSERT_TRUE(editor_.save(/*confirmed=*/true))
      << editor_.errorText().toStdString();
  EXPECT_EQ(editor_.warningText(), u""_s);
  EXPECT_EQ(saved_.count(), 1);
  EXPECT_EQ(Balance(card), -1250);
}

TEST_F(OperationEditorTest, AnAccountThatMayGoBelowZeroSavesAtOnce) {
  const core::Account card = AddCreditAccount("Card", kEur);
  const core::Category food = AddCategory("Food", CategoryKind::kExpense);
  editor_.startNew();
  editor_.setAmountText(u"12.50"_s);
  editor_.chooseCategory(food.id.value());

  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();
  EXPECT_EQ(editor_.warningText(), u""_s);
  EXPECT_EQ(Balance(card), -1250);
}

TEST_F(OperationEditorTest, AsksBeforeDeletingBelowZero) {
  const core::Account card = AddAccount("Card", kEur);
  const core::Category salary = AddCategory("Salary", CategoryKind::kIncome);
  const core::Category food = AddCategory("Food", CategoryKind::kExpense);
  const core::Operation income =
      services_.operation_service()
          ->Post(core::OperationDraft::Income(Date(2026, 10, 20), card.id,
                                              salary.id, Eur(10000), "")
                     .value())
          .value();
  ASSERT_TRUE(services_.operation_service()->Post(
      core::OperationDraft::Expense(Date(2026, 10, 22), card.id, food.id,
                                    Eur(6000), "")
          .value()));
  ASSERT_TRUE(editor_.load(income.id.value()));

  EXPECT_FALSE(editor_.deleteOperation());
  EXPECT_EQ(editor_.warningText(),
            u"Card goes below zero: -60.00 EUR on 10/22/26."_s);
  EXPECT_TRUE(editor_.isEditing());
  EXPECT_EQ(Balance(card), 4000);

  ASSERT_TRUE(editor_.deleteOperation(/*confirmed=*/true))
      << editor_.errorText().toStdString();
  EXPECT_EQ(Balance(card), -6000);
}

TEST_F(OperationEditorTest, DeletesAnOperation) {
  const core::Account card = AddAccount("Card", kEur);
  PostExpense(card, AddCategory("Food", CategoryKind::kExpense));
  const core::Operation stored =
      services_.operations()->Latest(core::OperationType::kExpense).value();
  ASSERT_TRUE(editor_.load(stored.id.value()));
  editor_.setAmountText(u"99"_s);  // not saved: the message tells the truth

  ASSERT_TRUE(editor_.deleteOperation()) << editor_.errorText().toStdString();

  EXPECT_EQ(saved_.count(), 1);
  EXPECT_EQ(editor_.savedText(), u"Expense 1.00 EUR deleted"_s);
  EXPECT_FALSE(editor_.isEditing());
  EXPECT_EQ(Balance(card), 0);
}

TEST_F(OperationEditorTest, OperationsOfArchivedAccountsCannotChange) {
  AddAccount("Card", kEur);
  const core::Account cash = AddAccount("Cash", kEur);
  PostExpense(cash, AddCategory("Food", CategoryKind::kExpense));
  const core::Operation stored =
      services_.operations()->Latest(core::OperationType::kExpense).value();
  ASSERT_TRUE(services_.account_service()->Archive(cash.id));

  // It can still be shown...
  ASSERT_TRUE(editor_.load(stored.id.value()));
  EXPECT_EQ(editor_.accountName(), u"Cash"_s);
  // ...but not changed or deleted (ADR-0019).
  EXPECT_FALSE(editor_.save());
  EXPECT_FALSE(editor_.errorText().isEmpty());
  EXPECT_FALSE(editor_.deleteOperation());
  EXPECT_EQ(saved_.count(), 0);
  EXPECT_TRUE(services_.operations()->Get(stored.id).has_value());
}

TEST_F(OperationEditorTest, StartingANewOneLeavesEditMode) {
  const core::Account card = AddAccount("Card", kEur);
  PostExpense(card, AddCategory("Food", CategoryKind::kExpense));
  ASSERT_TRUE(editor_.load(services_.operations()
                               ->Latest(core::OperationType::kExpense)
                               ->id.value()));

  editor_.startNew();

  EXPECT_FALSE(editor_.isEditing());
  EXPECT_TRUE(editor_.amountText().isEmpty());
}

// --- People and joint expenses (ADR-0023)

class JointExpenseEditorTest : public OperationEditorTest {
 protected:
  JointExpenseEditorTest() { editor_.startNew(); }

  // The shares' amounts as the form shows them.
  [[nodiscard]] QStringList ShareTexts() const {
    QStringList texts;
    for (const QVariant& share : editor_.shares()) {
      texts.append(share.toMap().value(u"amountText"_s).toString());
    }
    return texts;
  }

  core::Account card_ = AddCreditAccount("Card", kEur);
  core::Category dinner_ = AddCategory("Dinner", CategoryKind::kExpense);
  core::Person anna_ = AddPerson("Anna");
  core::Person boris_ = AddPerson("Boris");
};

// "Split equally": the others get the amount divided by everyone, rounded
// down; the rest is your share.
TEST_F(JointExpenseEditorTest, SplitsEquallyAndSavesTheShares) {
  editor_.setAmountText(u"100"_s);
  editor_.chooseCategory(dinner_.id.value());
  EXPECT_TRUE(editor_.canShare());
  EXPECT_EQ(editor_.peopleToShare().size(), 2);

  editor_.addShare(anna_.id.value());
  editor_.addShare(boris_.id.value());
  EXPECT_TRUE(editor_.peopleToShare().isEmpty());
  EXPECT_FALSE(editor_.valid());  // the shares have no amounts yet
  editor_.splitEqually();

  EXPECT_EQ(ShareTexts(), QStringList({u"33.33"_s, u"33.33"_s}));
  EXPECT_EQ(editor_.yourShareText(), u"33.34"_s);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  EXPECT_EQ(Balance(card_), -10000);
  EXPECT_EQ(Balance(DebtAccount(anna_, kEur)), 3333);
  EXPECT_EQ(Balance(DebtAccount(boris_, kEur)), 3333);
  const core::Operation stored =
      services_.operations()->Latest(core::OperationType::kExpense).value();
  EXPECT_TRUE(stored.draft.has_shares());
}

TEST_F(JointExpenseEditorTest, SharesCannotBeMoreThanTheAmount) {
  editor_.setAmountText(u"10"_s);
  editor_.chooseCategory(dinner_.id.value());
  editor_.addShare(anna_.id.value());
  editor_.setShareAmount(0, u"10.01"_s);

  EXPECT_TRUE(editor_.sharesTooLarge());
  EXPECT_FALSE(editor_.valid());

  editor_.setShareAmount(0, u"10"_s);  // all of it: your share is 0
  EXPECT_FALSE(editor_.sharesTooLarge());
  EXPECT_EQ(editor_.yourShareText(), u"0.00"_s);
  EXPECT_TRUE(editor_.valid());

  editor_.removeShare(0);
  EXPECT_TRUE(editor_.shares().isEmpty());
  EXPECT_EQ(editor_.yourShareText(), QString());
}

TEST_F(JointExpenseEditorTest, OnlyAnExpenseIsShared) {
  editor_.addShare(anna_.id.value());
  editor_.setType(u"income"_s);

  EXPECT_FALSE(editor_.canShare());
  EXPECT_TRUE(editor_.shares().isEmpty());
  editor_.addShare(anna_.id.value());
  EXPECT_TRUE(editor_.shares().isEmpty());
}

TEST_F(JointExpenseEditorTest, EditingKeepsTheSharesAndOffersNoRefund) {
  const core::Account anna_eur = DebtAccount(anna_, kEur);
  const core::Operation posted =
      services_.operation_service()
          ->Post(core::OperationDraft::Expense(
                     Date(2026, 10, 20), card_.id, dinner_.id, Eur(9000), "",
                     {{.account_id = anna_eur.id, .amount = Eur(3000)}})
                     .value())
          .value();

  ASSERT_TRUE(editor_.load(posted.id.value()));

  EXPECT_EQ(editor_.amountText(), u"90.00"_s);
  EXPECT_EQ(ShareTexts(), QStringList({u"30.00"_s}));
  EXPECT_EQ(editor_.yourShareText(), u"60.00"_s);
  EXPECT_FALSE(editor_.canRefund());

  editor_.setComment(u"pizza"_s);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();
  const core::Operation stored = services_.operations()->Get(posted.id).value();
  ASSERT_EQ(stored.draft.shares().size(), 1U);
  EXPECT_EQ(stored.draft.shares().front().amount, Eur(3000));
  EXPECT_EQ(stored.draft.comment(), "pizza");
}

// Lending: a transfer to a person, in the currency of the account it comes
// from; their account is created on the way.
TEST_F(JointExpenseEditorTest, LendsToAPerson) {
  editor_.setType(u"transfer"_s);
  editor_.chooseAccount(card_.id.value());
  editor_.chooseToPerson(anna_.id.value());
  editor_.setAmountText(u"50"_s);

  EXPECT_EQ(editor_.toAccountName(), u"Anna · EUR"_s);
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();
  EXPECT_EQ(Balance(DebtAccount(anna_, kEur)), 5000);

  // Paid back in dollars: a USD account for Anna, into a USD account.
  const core::Account dollars = AddCreditAccount("Dollars", kUsd);
  editor_.startNew();
  editor_.setType(u"transfer"_s);
  editor_.chooseToAccount(dollars.id.value());
  editor_.choosePerson(anna_.id.value());
  EXPECT_EQ(editor_.accountName(), u"Anna · USD"_s);
  EXPECT_FALSE(editor_.needsAmountIn());
}

// --- Refunds (ADR-0022)

// A 100.00 EUR "Train ticket" on the card on 2026-10-20. The accounts may go
// below zero, so only the over-refund check warns.
class RefundEditorTest : public OperationEditorTest {
 protected:
  [[nodiscard]] core::Operation Post(const core::OperationDraft& draft) {
    return services_.operation_service()->Post(draft).value();
  }

  core::Operation RefundOfTicket(std::int64_t minor_units) {
    return Post(core::OperationDraft::Refund(Date(2026, 10, 22), card_.id,
                                             travel_.id, Eur(minor_units), "",
                                             ticket_.id)
                    .value());
  }

  core::Account card_ = AddCreditAccount("Card", kEur);
  core::Account cash_ = AddCreditAccount("Cash", kEur);
  core::Account dollars_ = AddCreditAccount("Dollars", kUsd);
  core::Category travel_ = AddCategory("Travel", CategoryKind::kExpense);
  core::Category food_ = AddCategory("Food", CategoryKind::kExpense);
  core::Operation ticket_ =
      Post(core::OperationDraft::Expense(Date(2026, 10, 20), card_.id,
                                         travel_.id, Eur(10000), "Train ticket")
               .value());
};

TEST_F(RefundEditorTest, AddsARefundWithoutALink) {
  editor_.startNew();
  editor_.setType(u"refund"_s);
  editor_.setAmountText(u"1.50"_s);
  editor_.chooseCategory(food_.id.value());  // an expense category

  EXPECT_FALSE(editor_.isLinkedRefund());
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();
  EXPECT_EQ(editor_.savedText(), u"Refund 1.50 EUR saved"_s);
  const core::Operation stored =
      services_.operations()->Latest(core::OperationType::kRefund).value();
  EXPECT_EQ(stored.draft.refund_of(), std::nullopt);
  EXPECT_EQ(stored.draft.movements().front().amount, Eur(150));
}

TEST_F(RefundEditorTest, StartsARefundOfTheExpenseBeingEdited) {
  RefundOfTicket(4000);
  ASSERT_TRUE(editor_.load(ticket_.id.value()));
  ASSERT_TRUE(editor_.canRefund());

  ASSERT_TRUE(editor_.startRefund());

  EXPECT_FALSE(editor_.isEditing());
  EXPECT_EQ(editor_.type(), u"refund"_s);
  EXPECT_TRUE(editor_.isLinkedRefund());
  EXPECT_EQ(editor_.refundOfText(),
            u"Refund of 'Train ticket', 20 Oct 2026, 100.00 EUR"_s);
  EXPECT_EQ(editor_.amountText(), u"60.00"_s);  // not refunded yet
  EXPECT_EQ(editor_.accountName(), u"Card"_s);
  EXPECT_EQ(editor_.categoryName(), u"Travel"_s);
  EXPECT_TRUE(editor_.isToday());
  EXPECT_EQ(editor_.requiredCurrencyCode(), u"EUR"_s);

  // The category and the type are locked; the account stays in EUR.
  editor_.chooseCategory(food_.id.value());
  editor_.setType(u"expense"_s);
  editor_.chooseAccount(dollars_.id.value());
  EXPECT_EQ(editor_.categoryName(), u"Travel"_s);
  EXPECT_EQ(editor_.type(), u"refund"_s);
  EXPECT_EQ(editor_.accountName(), u"Card"_s);
  editor_.chooseAccount(cash_.id.value());
  EXPECT_EQ(editor_.accountName(), u"Cash"_s);

  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();
  EXPECT_EQ(editor_.savedText(), u"Refund 60.00 EUR saved"_s);
  const core::Operation stored =
      services_.operations()->Latest(core::OperationType::kRefund).value();
  EXPECT_EQ(stored.draft.refund_of(), ticket_.id);
  EXPECT_EQ(stored.draft.movements().front().account_id, cash_.id);
}

TEST_F(RefundEditorTest, AFullyRefundedExpenseStartsWithoutAnAmount) {
  RefundOfTicket(10000);
  ASSERT_TRUE(editor_.load(ticket_.id.value()));

  ASSERT_TRUE(editor_.startRefund());

  EXPECT_TRUE(editor_.amountText().isEmpty());
  EXPECT_FALSE(editor_.valid());
}

TEST_F(RefundEditorTest, AsksBeforeRefundingMoreThanTheExpense) {
  RefundOfTicket(8000);
  ASSERT_TRUE(editor_.load(ticket_.id.value()));
  ASSERT_TRUE(editor_.startRefund());
  editor_.setAmountText(u"30"_s);

  EXPECT_FALSE(editor_.save());
  EXPECT_EQ(editor_.warningText(),
            u"Refunds of 'Train ticket' would be 110.00 EUR, more than the "
            u"expense (100.00 EUR)."_s);
  EXPECT_EQ(saved_.count(), 0);
  ASSERT_TRUE(editor_.save(true)) << editor_.errorText().toStdString();
  EXPECT_EQ(saved_.count(), 1);
}

TEST_F(RefundEditorTest, AsksBeforeEditingAnExpenseBelowItsRefunds) {
  RefundOfTicket(4000);
  ASSERT_TRUE(editor_.load(ticket_.id.value()));
  editor_.setAmountText(u"30"_s);

  EXPECT_FALSE(editor_.save());
  EXPECT_EQ(editor_.warningText(),
            u"Refunds of 'Train ticket' would be 40.00 EUR, more than the "
            u"expense (30.00 EUR)."_s);
}

TEST_F(RefundEditorTest, EditingALinkedRefundShowsItsExpense) {
  const core::Operation refund = RefundOfTicket(4000);

  ASSERT_TRUE(editor_.load(refund.id.value()));

  EXPECT_TRUE(editor_.isLinkedRefund());
  EXPECT_EQ(editor_.refundOfText(),
            u"Refund of 'Train ticket', 20 Oct 2026, 100.00 EUR"_s);
  EXPECT_FALSE(editor_.canRefund());
  editor_.chooseCategory(food_.id.value());
  EXPECT_EQ(editor_.categoryName(), u"Travel"_s);

  editor_.startNew();
  EXPECT_FALSE(editor_.isLinkedRefund());
  EXPECT_TRUE(editor_.refundOfText().isEmpty());
}

TEST_F(RefundEditorTest, OnlyAnExpenseOnAnActiveAccountCanBeRefunded) {
  const core::Category salary = AddCategory("Salary", CategoryKind::kIncome);
  const core::Operation income =
      Post(core::OperationDraft::Income(Date(2026, 10, 20), card_.id, salary.id,
                                        Eur(500), "")
               .value());
  ASSERT_TRUE(editor_.load(income.id.value()));
  EXPECT_FALSE(editor_.canRefund());
  EXPECT_FALSE(editor_.startRefund());

  ASSERT_TRUE(services_.account_service()->Archive(card_.id));
  ASSERT_TRUE(editor_.load(ticket_.id.value()));
  EXPECT_FALSE(editor_.canRefund());
  EXPECT_FALSE(editor_.startRefund());
  EXPECT_TRUE(editor_.isEditing());
}

// The core refuses deleting an expense with refunds; the form says why.
TEST_F(RefundEditorTest, AnExpenseWithRefundsCannotBeDeleted) {
  RefundOfTicket(4000);
  ASSERT_TRUE(editor_.load(ticket_.id.value()));

  EXPECT_FALSE(editor_.deleteOperation());
  EXPECT_EQ(editor_.errorText(),
            u"this expense has refunds; delete them first"_s);
}

}  // namespace
}  // namespace mymoney::ui::test

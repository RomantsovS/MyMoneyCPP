#include "importer/document_import.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/services_test_base.h"
#include "core/strong_id.h"
#include "core/test_util.h"
#include "importer/catalogue_import.h"
#include "importer/catalogue_plan.h"
#include "importer/document_plan.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {
namespace {

constexpr core::CurrencyCode kRub("RUB");

class DocumentImportTest : public core::test::ServicesTestBase {
 protected:
  DocumentImportTest() {
    backup_.currencies = {{.ref = "rub", .code = "643", .name = "руб"}};
    backup_.wallets = {
        {.ref = "card", .name = "Карта", .currency = "rub", .expenses = true},
    };
    backup_.categories = {
        {.ref = "food", .parent = "", .name = "Еда", .expense = true},
        {.ref = "salary", .parent = "", .name = "Зарплата", .income = true},
    };
    backup_.people = {{.ref = "anna", .name = "Анна"}};
    backup_.labels = {{.ref = "trip", .name = "Отпуск"}};
  }

  static OneCOperation Op(std::string ref, OneCOperationType type,
                          std::int64_t hundredths,
                          std::string category = "food") {
    OneCOperation operation;
    operation.ref = std::move(ref);
    operation.date.date = core::test::Date(2020, 1, 5);
    operation.posted = true;
    operation.type = type;
    operation.wallet = "card";
    operation.category = std::move(category);
    operation.currency = "rub";
    operation.amount = {.hundredths = hundredths};
    return operation;
  }

  // Plans and writes everything; the operation ids, or the error.
  core::Result<std::vector<core::OperationId>> Import() {
    const core::Result<CataloguePlan> plan = PlanCatalogues(backup_);
    if (!plan) {
      return std::unexpected(plan.error());
    }
    core::Result<ImportedCatalogues> catalogues =
        WriteCatalogues(*plan, {
                                   .currencies = &currencies_,
                                   .accounts = &account_service_,
                                   .categories = &category_service_,
                                   .people = &person_service_,
                                   .labels = &label_service_,
                               });
    const core::Result<DocumentPlan> documents = PlanDocuments(backup_, *plan);
    if (!catalogues || !documents) {
      return std::unexpected(!catalogues ? catalogues.error()
                                         : documents.error());
    }
    imported_ = std::move(*catalogues);
    return WriteDocuments(*documents, imported_,
                          {
                              .currencies = &currencies_,
                              .operations = &operation_service_,
                              .debts = &debt_service_,
                          },
                          [&](std::size_t done, std::size_t total) {
                            progress_.emplace_back(done, total);
                          });
  }

  OneCBackup backup_;
  ImportedCatalogues imported_;
  std::vector<std::pair<std::size_t, std::size_t>> progress_;
};

TEST_F(DocumentImportTest, PostsThePlanThroughTheServices) {
  OneCOperation joint = Op("j", OneCOperationType::kExpense, 3000);
  joint.joint = true;
  joint.person = "anna";
  joint.joint_amount = {.hundredths = 3000};
  joint.debt_amount = {.hundredths = 1000};
  joint.label = "trip";
  OneCOperation reversal = Op("r", OneCOperationType::kReversal, 2000);
  reversal.basis = "e";
  OneCOperation debit = Op("d", OneCOperationType::kDebt, 500, "");
  debit.debt_type = OneCDebtType::kDebit;
  debit.person = "anna";
  backup_.operations = {
      joint,
      Op("i", OneCOperationType::kIncome, 10000, "salary"),
      Op("e", OneCOperationType::kExpense, 5000),
      reversal,
      debit,
  };

  const core::Result<std::vector<core::OperationId>> ids = Import();
  ASSERT_TRUE(ids) << ids.error().message;
  ASSERT_EQ(ids->size(), 5U);

  const core::AccountId card = imported_.accounts.at("card").id;
  // -30 + 100 - 50 + 20 - 5
  EXPECT_EQ(balance_service_.GetBalance(card).value(), core::Money(3500, kRub));
  const core::Account anna =
      debt_service_.DebtAccount(imported_.people.at("anna"), kRub).value();
  EXPECT_EQ(balance_service_.GetBalance(anna.id).value(),
            core::Money(1500, kRub));  // her share 10 + the loan 5

  const core::Operation shared = operations_.Get(ids->at(0)).value();
  EXPECT_TRUE(shared.draft.has_shares());
  EXPECT_EQ(shared.draft.labels(),
            (std::vector<core::LabelId>{imported_.labels.at("trip")}));
  // A Сторно comes after the day's other documents: the last one, a refund
  // of the expense (ids[2]).
  EXPECT_EQ(operations_.Get(ids->at(4))->draft.refund_of(), ids->at(2));

  ASSERT_FALSE(progress_.empty());
  EXPECT_EQ(progress_.back(), std::make_pair(std::size_t{5}, std::size_t{5}));
}

// An amount must fit its currency's minor unit exactly.
TEST_F(DocumentImportTest, AnAmountWithTooManyDecimalsStopsIt) {
  constexpr core::CurrencyCode kJpy("JPY");
  currencies_.Add(core::Currency::Create(kJpy, 0).value()).value();
  backup_.currencies.push_back({.ref = "jpy", .code = "", .name = "JPY"});
  backup_.wallets.push_back(
      {.ref = "yen", .name = "Иены", .currency = "jpy", .expenses = true});
  OneCOperation whole = Op("w", OneCOperationType::kExpense, 200);
  whole.wallet = "yen";
  whole.currency = "jpy";
  OneCOperation cents = whole;
  cents.ref = "c";
  cents.amount = {.hundredths = 150};
  backup_.operations = {whole, cents};

  const core::Result<std::vector<core::OperationId>> ids = Import();
  ASSERT_FALSE(ids);
  EXPECT_EQ(ids.error().code, core::ErrorCode::kInvalidArgument);
  EXPECT_EQ(ids.error().message,
            "importing 2020-01-05 Расход 1.50 JPY 'Иены': the amount 1.50 has "
            "more decimals than JPY has (0)");
  // The first expense was posted as 2 yen.
  EXPECT_EQ(
      balance_service_.GetBalance(imported_.accounts.at("yen").id).value(),
      core::Money(-2, kJpy));
}

}  // namespace
}  // namespace mymoney::importer

#include "importer/register_check.h"

#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <set>
#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "core/category.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/services_test_base.h"
#include "core/test_util.h"
#include "importer/catalogue_import.h"
#include "importer/catalogue_plan.h"
#include "importer/document_import.h"
#include "importer/document_plan.h"
#include "importer/one_c_backup.h"

// ADR-0026, item 9: the old app's registers replayed from the documents, and
// the check of an import against them.

namespace mymoney::importer {
namespace {

using core::CategoryKind;
using std::chrono::year_month;

year_month Month(int year, unsigned month) {
  return std::chrono::year(year) / std::chrono::month(month);
}

class RegisterCheckTest : public core::test::ServicesTestBase {
 protected:
  RegisterCheckTest() {
    backup_.currencies = {{.ref = "rub", .code = "643", .name = "руб"}};
    backup_.wallets = {
        {.ref = "card", .name = "Карта", .currency = "rub", .expenses = true},
        {
            .ref = "cash",
            .name = "Наличные",
            .currency = "rub",
            .expenses = true,
        },
    };
    backup_.categories = {
        {.ref = "food", .parent = "", .name = "Еда", .expense = true},
        {.ref = "salary", .parent = "", .name = "Зарплата", .income = true},
    };
    backup_.people = {{.ref = "anna", .name = "Анна"}};
    backup_.opening_balances = {
        {
            .ref = "ob",
            .date = {.date = core::test::Date(2020, 1, 1)},
            .posted = true,
            .wallet = "cash",
            .amount = {.hundredths = 100000},
            .comment = "",
        },
    };

    OneCOperation joint = Op("j", OneCOperationType::kExpense, 1, 10, 3000);
    joint.joint = true;
    joint.person = "anna";
    joint.joint_amount = {.hundredths = 3000};
    joint.debt_amount = {.hundredths = 1000};
    OneCOperation transfer = Op("t", OneCOperationType::kTransfer, 2, 1, 2000);
    transfer.wallet = "cash";
    transfer.receiver_wallet = "card";
    transfer.receiver_amount = {.hundredths = 2000};
    OneCOperation debit = Op("d", OneCOperationType::kDebt, 2, 2, 500);
    debit.debt_type = OneCDebtType::kDebit;
    debit.person = "anna";
    debit.category.clear();
    OneCOperation write_off = Op("w", OneCOperationType::kDebt, 2, 3, 300);
    write_off.debt_type = OneCDebtType::kWriteOff;
    write_off.person = "anna";
    write_off.category.clear();
    OneCOperation reduction = Op("r", OneCOperationType::kReversal, 3, 1, 4000);
    reduction.category = "salary";
    reduction.basis = "i";
    OneCOperation joint_reversal = joint;
    joint_reversal.ref = "jr";
    joint_reversal.type = OneCOperationType::kReversal;
    joint_reversal.date.date = core::test::Date(2020, 3, 2);
    joint_reversal.basis = "j";
    backup_.operations = {
        Op("e", OneCOperationType::kExpense, 1, 5, 5000),
        joint,
        Op("i", OneCOperationType::kIncome, 1, 20, 10000, "salary"),
        transfer,
        debit,
        write_off,
        reduction,
        joint_reversal,
    };
  }

  // A posted document of 2020 from the card, in rubles.
  static OneCOperation Op(std::string ref, OneCOperationType type,
                          unsigned month, unsigned day, std::int64_t hundredths,
                          std::string category = "food") {
    OneCOperation operation;
    operation.ref = std::move(ref);
    operation.date.date = core::test::Date(2020, month, day);
    operation.posted = true;
    operation.type = type;
    operation.wallet = "card";
    operation.category = std::move(category);
    operation.currency = "rub";
    operation.amount = {.hundredths = hundredths};
    return operation;
  }

  // Plans and writes the backup; the test fails on an error.
  void Import() {
    const core::Result<CataloguePlan> plan = PlanCatalogues(backup_);
    ASSERT_TRUE(plan) << plan.error().message;
    plan_ = *plan;
    const core::Result<ImportedCatalogues> catalogues =
        WriteCatalogues(plan_, {
                                   .currencies = &currencies_,
                                   .accounts = &account_service_,
                                   .categories = &category_service_,
                                   .people = &person_service_,
                                   .labels = &label_service_,
                               });
    ASSERT_TRUE(catalogues) << catalogues.error().message;
    imported_ = *catalogues;
    const core::Result<DocumentPlan> documents = PlanDocuments(backup_, plan_);
    ASSERT_TRUE(documents) << documents.error().message;
    const auto written = WriteDocuments(*documents, imported_,
                                        {
                                            .currencies = &currencies_,
                                            .operations = &operation_service_,
                                            .debts = &debt_service_,
                                        },
                                        nullptr);
    ASSERT_TRUE(written) << written.error().message;
  }

  core::Status Check() {
    return CheckRegisters(ReplayRegisters(backup_), plan_, imported_,
                          {
                              .currencies = &currencies_,
                              .accounts = &accounts_,
                              .operations = &operations_,
                          });
  }

  OneCBackup backup_;
  CataloguePlan plan_;
  ImportedCatalogues imported_;
};

TEST_F(RegisterCheckTest, ReplaysThePostingRules) {
  const OneCRegisters registers = ReplayRegisters(backup_);

  EXPECT_EQ(registers.first, Month(2020, 1));
  EXPECT_EQ(registers.last, Month(2020, 3));
  // Card: -50 - 30 + 100 | +20 - 5 | -40 (the income's Сторно) + 30.
  EXPECT_EQ(registers.wallets,
            (std::map<OneCRef, MonthlyTurnovers>{
                {"card",
                 {{Month(2020, 1), 2000},
                  {Month(2020, 2), 1500},
                  {Month(2020, 3), -1000}}},
                {"cash", {{Month(2020, 1), 100000}, {Month(2020, 2), -2000}}},
            }));
  // Anna owes her share, then the loan less the write-off, then the joint
  // expense is undone.
  EXPECT_EQ(registers.debts, (std::map<DebtKey, MonthlyTurnovers>{
                                 {{"anna", "rub"},
                                  {{Month(2020, 1), 1000},
                                   {Month(2020, 2), 200},
                                   {Month(2020, 3), -1000}}},
                             }));
  // Your share of the expenses; the write-off and the opening balance have
  // no category, so they are not in Затраты.
  const CategoryUse food{"food", CategoryKind::kExpense};
  const CategoryUse salary{"salary", CategoryKind::kIncome};
  EXPECT_EQ(
      registers.expenses,
      (std::map<ExpenseKey, MonthlyTurnovers>{
          {{food, "rub"}, {{Month(2020, 1), -7000}, {Month(2020, 3), 2000}}},
          {{salary, "rub"}, {{Month(2020, 1), 10000}, {Month(2020, 3), -4000}}},
      }));
  EXPECT_EQ(registers.wallet_months_differ,
            (std::map<OneCRef, std::set<year_month>>{
                {"card", {Month(2020, 1), Month(2020, 2)}},
            }));
  EXPECT_EQ(registers.category_months_differ,
            (std::set<std::pair<CategoryUse, year_month>>{
                {salary, Month(2020, 1)},
                {salary, Month(2020, 3)},
            }));
}

TEST_F(RegisterCheckTest, AnImportMatchesTheRegisters) {
  Import();
  const core::Status status = Check();
  EXPECT_TRUE(status) << status.error().message;
}

TEST_F(RegisterCheckTest, ADifferenceStopsTheImport) {
  Import();
  // An expense the old app does not have.
  const core::CategoryId food = imported_.categories.at(
      plan_.category_of.at({"food", CategoryKind::kExpense}));
  ASSERT_TRUE(core::OperationDraft::Expense(
                  core::test::Date(2020, 2, 10),
                  imported_.accounts.at("cash").id, food,
                  core::Money(100, imported_.currencies.at("rub")), "", {})
                  .and_then([&](const core::OperationDraft& draft) {
                    return operation_service_.Post(draft);
                  }));

  const core::Status status = Check();
  ASSERT_FALSE(status);
  EXPECT_EQ(status.error().code, core::ErrorCode::kRuleViolation);
  EXPECT_EQ(status.error().message,
            "the import does not match the old app's registers (2 "
            "differences):\n"
            "- account 'Наличные' at the end of 2020-02: the old app 980.00 "
            "RUB, MyMoney 979.00 RUB\n"
            "- category 'Еда' in 2020-02: the old app 0.00 RUB, MyMoney "
            "-1.00 RUB");
}

}  // namespace
}  // namespace mymoney::importer

#include "importer/document_plan.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/amount_text.h"
#include "core/error.h"
#include "core/operation.h"
#include "core/test_util.h"
#include "importer/catalogue_plan.h"
#include "importer/import_report.h"
#include "importer/one_c_backup.h"

// ADR-0026, items 5 and 6: every rule of the document table, on synthetic
// backups.

namespace mymoney::importer {
namespace {

using Strings = std::vector<std::string>;

OneCAmount Rub(std::int64_t hundredths) { return {.hundredths = hundredths}; }

class DocumentPlanTest : public ::testing::Test {
 protected:
  DocumentPlanTest() {
    backup_.currencies = {
        {.ref = "rub", .code = "643", .name = "руб"},
        {.ref = "usd", .code = "840", .name = "$"},
    };
    backup_.wallets = {
        {.ref = "card", .name = "Карта", .currency = "rub", .expenses = true},
        {
            .ref = "cash",
            .name = "Наличные",
            .currency = "rub",
            .expenses = true,
        },
        {
            .ref = "dollars",
            .name = "Доллары",
            .currency = "usd",
            .expenses = true,
        },
    };
    backup_.categories = {
        {.ref = "food", .parent = "", .name = "Еда", .expense = true},
        {.ref = "salary", .parent = "", .name = "Зарплата", .income = true},
    };
    backup_.people = {{.ref = "anna", .name = "Анна"}};
    backup_.labels = {{.ref = "trip", .name = "Отпуск"}};
  }

  // A posted document on 2020-01-05 from the card, in rubles.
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
    operation.amount = Rub(hundredths);
    return operation;
  }

  static OneCOperation Debt(std::string ref, OneCDebtType type,
                            std::int64_t hundredths) {
    OneCOperation operation =
        Op(std::move(ref), OneCOperationType::kDebt, hundredths, "");
    operation.debt_type = type;
    operation.person = "anna";
    return operation;
  }

  static OneCOperation Joint(std::string ref, std::int64_t paid,
                             std::int64_t joint, std::int64_t debt) {
    OneCOperation operation =
        Op(std::move(ref), OneCOperationType::kExpense, paid);
    operation.joint = true;
    operation.person = "anna";
    operation.joint_amount = Rub(joint);
    operation.debt_amount = Rub(debt);
    return operation;
  }

  static OneCOperation Reversal(std::string ref, std::string basis,
                                std::int64_t hundredths) {
    OneCOperation operation =
        Op(std::move(ref), OneCOperationType::kReversal, hundredths);
    operation.basis = std::move(basis);
    return operation;
  }

  // The plan, or the test fails.
  DocumentPlan Plan() {
    const core::Result<CataloguePlan> catalogues = PlanCatalogues(backup_);
    EXPECT_TRUE(catalogues) << catalogues.error().message;
    catalogues_ = catalogues.value_or(CataloguePlan{});
    core::Result<DocumentPlan> plan = PlanDocuments(backup_, catalogues_);
    EXPECT_TRUE(plan) << plan.error().message;
    return plan.value_or(DocumentPlan{});
  }

  std::string PlanError() {
    const core::Result<CataloguePlan> catalogues = PlanCatalogues(backup_);
    EXPECT_TRUE(catalogues) << catalogues.error().message;
    const core::Result<DocumentPlan> plan = PlanDocuments(backup_, *catalogues);
    if (plan) {
      return "(no error)";
    }
    EXPECT_EQ(plan.error().code, core::ErrorCode::kInvalidArgument);
    return plan.error().message;
  }

  [[nodiscard]] std::string Account(const PlannedAccountRef& ref) const {
    if (!ref.wallet.empty()) {
      for (const PlannedAccount& account : catalogues_.accounts) {
        if (account.wallet == ref.wallet) {
          return account.name;
        }
      }
    }
    for (const PlannedNamedItem& person : catalogues_.people) {
      if (person.ref == ref.person) {
        return std::format("@{}:{}", person.name, ref.currency.code());
      }
    }
    return "?";
  }

  // "expense Карта 12.50 Еда · share @Анна:RUB 5.00".
  [[nodiscard]] std::string Brief(const PlannedOperation& planned) const {
    static constexpr std::array<std::string_view, 4> kTypes = {
        "expense",
        "income",
        "transfer",
        "refund",
    };
    std::string text = std::format(
        "{} {} {}", kTypes.at(static_cast<std::size_t>(planned.type)),
        Account(planned.account),
        core::FormatAmount(planned.amount.hundredths, 2));
    if (planned.to.has_value()) {
      text += std::format(" -> {} {}", Account(*planned.to),
                          core::FormatAmount(planned.amount_in.hundredths, 2));
    }
    if (planned.category.has_value()) {
      text += " " + catalogues_.categories.at(*planned.category).name;
    }
    if (!planned.share_person.empty()) {
      text += std::format(" · share {} {}",
                          Account({
                              .wallet = {},
                              .person = planned.share_person,
                              .currency = planned.account.currency,
                          }),
                          core::FormatAmount(planned.share.hundredths, 2));
    }
    if (planned.refund_of.has_value()) {
      text += std::format(" · refund of #{}", *planned.refund_of);
    }
    return text;
  }

  [[nodiscard]] Strings Briefs(const DocumentPlan& plan) const {
    Strings briefs;
    for (const PlannedOperation& planned : plan.operations) {
      briefs.push_back(Brief(planned));
    }
    return briefs;
  }

  static Strings Report(const DocumentPlan& plan) {
    Strings lines;
    for (const ReportEntry& entry : plan.report) {
      lines.push_back(entry.what);
    }
    return lines;
  }

  OneCBackup backup_;
  CataloguePlan catalogues_;
};

TEST_F(DocumentPlanTest, ExpensesIncomesTransfersAndOpeningBalances) {
  OneCOperation expense = Op("e", OneCOperationType::kExpense, 1250);
  expense.label = "trip";
  expense.comment = "Обед";
  OneCOperation transfer = Op("t", OneCOperationType::kTransfer, 9000, "");
  transfer.receiver_wallet = "dollars";
  transfer.receiver_amount = Rub(100);
  backup_.operations = {
      expense,
      Op("i", OneCOperationType::kIncome, 10000, "salary"),
      transfer,
  };
  backup_.opening_balances = {
      {
          .ref = "ob",
          .date = {.date = core::test::Date(2015, 1, 31)},
          .posted = true,
          .wallet = "cash",
          .amount = Rub(1000000),
          .comment = "Начало",
      },
  };

  const DocumentPlan plan = Plan();
  EXPECT_EQ(plan.documents, 4U);
  EXPECT_EQ(Briefs(plan), (Strings{
                              "income Наличные 10000.00 Opening balance",
                              "expense Карта 12.50 Еда",
                              "income Карта 100.00 Зарплата",
                              "transfer Карта 90.00 -> Доллары 1.00",
                          }));
  EXPECT_EQ(plan.operations.at(0).comment, "Начало");
  EXPECT_EQ(plan.operations.at(1).comment, "Обед");
  EXPECT_EQ(plan.operations.at(1).labels, (std::vector<OneCRef>{"trip"}));
  EXPECT_EQ(plan.operations.at(1).date, core::test::Date(2020, 1, 5));
  EXPECT_EQ(plan.operations.at(1).source,
            "2020-01-05 Расход 12.50 RUB 'Карта' «Обед»");
  EXPECT_TRUE(plan.report.empty());
}

TEST_F(DocumentPlanTest, DebtDocuments) {
  OneCOperation with_category = Debt("w1", OneCDebtType::kWriteOff, 700);
  with_category.category = "food";
  backup_.operations = {
      Debt("d", OneCDebtType::kDebit, 5000),
      Debt("c", OneCDebtType::kCredit, 2000),
      with_category,
      Debt("w2", OneCDebtType::kWriteOff, 300),
      Debt("a", OneCDebtType::kAccrual, 400),
      Debt("n", OneCDebtType::kWriteOff, -500),
      Debt("o", OneCDebtType::kOffset, 100),
  };

  const DocumentPlan plan = Plan();
  EXPECT_EQ(Briefs(plan), (Strings{
                              "transfer Карта 50.00 -> @Анна:RUB 50.00",
                              "transfer @Анна:RUB 20.00 -> Карта 20.00",
                              "expense @Анна:RUB 7.00 Еда",
                              "expense @Анна:RUB 3.00 Debt written off",
                              "income @Анна:RUB 4.00 Debt credited",
                              "income @Анна:RUB 5.00 Debt credited",
                          }));
  EXPECT_EQ(Report(plan), (Strings{
                              "a negative amount: imported as Зачисление of "
                              "5.00",
                              "a Взаимозачет moves a debt between two labels "
                              "of one person",
                          }));
  EXPECT_EQ(plan.report.at(1).rule, ReportRule::kSkipped);
}

TEST_F(DocumentPlanTest, JointExpenses) {
  OneCOperation no_person = Joint("np", 1500, 1500, 0);
  no_person.person.clear();
  OneCOperation friend_paid = Joint("fp", 0, 3000, 1000);
  friend_paid.wallet.clear();
  backup_.operations = {
      Joint("you", 3000, 3000, 1000),   // you paid; Anna owes 10.00
      Joint("more", 4000, 3000, 1000),  // Сумма = joint + debt
      friend_paid,                      // Anna paid; you owe 10.00
      no_person,
      Joint("zero", 0, 0, 0),
  };

  const DocumentPlan plan = Plan();
  EXPECT_EQ(Briefs(plan), (Strings{
                              "expense Карта 30.00 Еда · share @Анна:RUB 10.00",
                              "expense Карта 40.00 Еда · share @Анна:RUB 10.00",
                              "expense @Анна:RUB 10.00 Еда",
                              "expense Карта 15.00 Еда",
                          }));
  EXPECT_EQ(Report(plan), (Strings{
                              "the person paid it: an expense of 10.00 from "
                              "their debt account",
                              "a joint expense with no amounts",
                          }));
}

// You paid, yet the entries say you owe the person too: no MyMoney
// operation has these entries.
TEST_F(DocumentPlanTest, AJointExpenseThatDoesNotBalanceStopsTheImport) {
  backup_.operations = {Joint("bad", 3000, 5000, 1000)};
  EXPECT_EQ(PlanError(),
            "the backup: 2020-01-05 Расход 30.00 RUB 'Карта' @Анна (bad): a "
            "joint expense whose entries are not an expense with a share");
}

TEST_F(DocumentPlanTest, ReversalsOfExpenses) {
  OneCOperation on_dollars = Reversal("r2", "e", 100);
  on_dollars.wallet = "dollars";
  on_dollars.currency = "usd";
  OneCOperation joint_reversal = Joint("jr", 3000, 3000, 1000);
  joint_reversal.type = OneCOperationType::kReversal;
  joint_reversal.basis = "j";
  backup_.operations = {
      Reversal("r1", "e", 4000),  // before its expense in the file
      Op("e", OneCOperationType::kExpense, 10000),
      on_dollars,
      Joint("j", 3000, 3000, 1000),
      joint_reversal,
  };

  const DocumentPlan plan = Plan();
  EXPECT_EQ(Briefs(plan), (Strings{
                              "expense Карта 100.00 Еда",
                              "expense Карта 30.00 Еда · share @Анна:RUB 10.00",
                              "refund Карта 40.00 Еда · refund of #0",
                              "refund Доллары 1.00 Еда",
                              "refund Карта 20.00 Еда",
                              "transfer @Анна:RUB 10.00 -> Карта 10.00",
                          }));
  EXPECT_EQ(Report(plan),
            (Strings{
                "its wallet's currency is not the expense's: a refund "
                "without a link",
                "a refund of 20.00 without a link and a transfer of 10.00 "
                "from the person's debt account",
            }));
}

TEST_F(DocumentPlanTest, AReversalOfAnIncomeReducesIt) {
  OneCOperation income = Op("i", OneCOperationType::kIncome, 10000, "salary");
  income.comment = "Премия";
  OneCOperation reversal = Reversal("r", "i", 3000);
  reversal.category = "salary";
  reversal.date.date = core::test::Date(2020, 2, 1);
  const OneCOperation undone =
      Op("i2", OneCOperationType::kIncome, 500, "salary");
  OneCOperation undo = Reversal("r2", "i2", 500);
  undo.category = "salary";
  backup_.operations = {income, reversal, undone, undo};

  const DocumentPlan plan = Plan();
  EXPECT_EQ(Briefs(plan), (Strings{"income Карта 70.00 Зарплата"}));
  EXPECT_EQ(plan.operations.at(0).comment,
            "Премия · reduced by 30.00 (Сторно on 2020-02-01)");
  EXPECT_EQ(Report(plan),
            (Strings{
                "reduced by 30.00 (Сторно on 2020-02-01) to 70.00",
                "reduced by 5.00 (Сторно on 2020-01-05) to zero: not "
                "imported",
            }));
  EXPECT_EQ(plan.report.at(0).rule, ReportRule::kIncomeReduced);
}

TEST_F(DocumentPlanTest, AnIncomeOnAnExpenseCategoryIsARefund) {
  backup_.operations = {Op("cashback", OneCOperationType::kIncome, 250)};

  const DocumentPlan plan = Plan();
  EXPECT_EQ(Briefs(plan), (Strings{"refund Карта 2.50 Еда"}));
  EXPECT_EQ(plan.report.at(0).rule, ReportRule::kRefund);
}

TEST_F(DocumentPlanTest, DocumentsThatChangeNothingAreSkipped) {
  OneCOperation to_itself = Op("t", OneCOperationType::kTransfer, 500, "");
  to_itself.receiver_wallet = "card";
  to_itself.receiver_amount = Rub(500);
  OneCOperation deleted = Op("d", OneCOperationType::kExpense, 100);
  deleted.deleted = true;
  OneCOperation unposted = Op("u", OneCOperationType::kExpense, 100);
  unposted.posted = false;
  backup_.operations = {
      to_itself,
      deleted,
      unposted,
      Op("z", OneCOperationType::kExpense, 0),
  };

  const DocumentPlan plan = Plan();
  EXPECT_TRUE(plan.operations.empty());
  EXPECT_EQ(plan.documents, 4U);
  EXPECT_EQ(Report(plan), (Strings{
                              "a transfer from a wallet to itself",
                              "marked for deletion",
                              "not posted",
                              "an expense of zero",
                          }));
}

// Two expenses without a wallet and the same day's write-off they add up
// to.
TEST_F(DocumentPlanTest, ExpensesWithoutAWalletArePaidByTheDaysWriteOff) {
  OneCOperation first = Op("e1", OneCOperationType::kExpense, 800000);
  first.wallet.clear();
  OneCOperation second = Op("e2", OneCOperationType::kExpense, 150000);
  second.wallet.clear();
  backup_.operations = {
      first,
      second,
      Debt("off", OneCDebtType::kWriteOff, 950000),
  };

  const DocumentPlan plan = Plan();
  EXPECT_EQ(Briefs(plan), (Strings{
                              "expense @Анна:RUB 8000.00 Еда",
                              "expense @Анна:RUB 1500.00 Еда",
                          }));
  ASSERT_EQ(plan.report.size(), 3U);
  EXPECT_EQ(plan.report.at(0).rule, ReportRule::kPaidByPerson);
  EXPECT_EQ(plan.report.at(2).rule, ReportRule::kWriteOffUsedUp);

  backup_.operations.at(2).amount = Rub(900000);
  EXPECT_EQ(PlanError(),
            "the backup: 2020-01-05 Расход 8000.00 RUB (e1): it has no "
            "wallet, and no write-off of that day adds up to the expenses "
            "without a wallet");
}

TEST_F(DocumentPlanTest, DocumentsThatFitNoRuleStopTheImport) {
  OneCOperation transfer = Op("t", OneCOperationType::kTransfer, 500, "");
  transfer.receiver_wallet = "cash";
  transfer.receiver_amount = Rub(400);
  backup_.operations = {transfer};
  EXPECT_EQ(PlanError(),
            "the backup: 2020-01-05 Перевод 5.00 RUB 'Карта' (t): a transfer "
            "in one currency with different amounts");

  backup_.operations = {Reversal("r", "t2", 100)};
  EXPECT_EQ(PlanError(),
            "the backup: 2020-01-05 Сторно 1.00 RUB 'Карта' (r): its original "
            "is not in the backup or not posted");

  const OneCOperation income =
      Op("i", OneCOperationType::kIncome, 100, "salary");
  OneCOperation reversal = Reversal("r", "i", 100);
  reversal.wallet = "cash";
  backup_.operations = {income, reversal};
  EXPECT_EQ(PlanError(),
            "the backup: 2020-01-05 Сторно 1.00 RUB 'Наличные' (r): a Сторно "
            "of an income on another wallet cannot reduce it");
}

}  // namespace
}  // namespace mymoney::importer

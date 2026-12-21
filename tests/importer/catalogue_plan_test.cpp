#include "importer/catalogue_plan.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/category.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "importer/one_c_backup.h"

// ADR-0026, item 4: synthetic catalogues, never real data.

namespace mymoney::importer {
namespace {

using core::CategoryKind;
constexpr CategoryKind kExpense = CategoryKind::kExpense;
constexpr CategoryKind kIncome = CategoryKind::kIncome;
constexpr core::CurrencyCode kRub("RUB");

// The three categories every plan starts with.
constexpr std::size_t kFirstOwn = 3;

OneCCategory Folder(std::string ref, std::string parent, std::string name,
                    bool expense = true, bool income = false) {
  return {
      .ref = std::move(ref),
      .parent = std::move(parent),
      .name = std::move(name),
      .is_folder = true,
      .expense = expense,
      .income = income,
  };
}

OneCCategory Item(std::string ref, std::string parent, std::string name,
                  bool expense, bool income = false) {
  return {
      .ref = std::move(ref),
      .parent = std::move(parent),
      .name = std::move(name),
      .is_folder = false,
      .expense = expense,
      .income = income,
  };
}

OneCOperation Op(std::string ref, OneCOperationType type, std::string category,
                 std::int64_t hundredths = 100) {
  OneCOperation operation;
  operation.ref = std::move(ref);
  operation.posted = true;
  operation.type = type;
  operation.category = std::move(category);
  operation.currency = "rub";
  operation.amount = {.hundredths = hundredths};
  return operation;
}

OneCBackup WithRubles() {
  OneCBackup backup;
  backup.currencies.push_back({.ref = "rub", .code = "643", .name = "руб"});
  return backup;
}

PlannedCategory Group(std::string name, CategoryKind kind) {
  return {
      .name = std::move(name),
      .kind = kind,
      .is_group = true,
      .group = std::nullopt,
  };
}

PlannedCategory Category(std::string name, CategoryKind kind,
                         std::optional<std::size_t> group = std::nullopt) {
  return {
      .name = std::move(name),
      .kind = kind,
      .is_group = false,
      .group = group,
  };
}

TEST(CataloguePlanTest, MapsCurrenciesByCodeOrName) {
  OneCBackup backup = WithRubles();
  backup.currencies.push_back({.ref = "usdt", .code = "", .name = " USDT"});
  backup.currencies.push_back({.ref = "xxx", .code = "999", .name = "?"});
  backup.wallets.push_back({.ref = "w1", .name = "Карта", .currency = "rub"});
  OneCOperation debt = Op("d1", OneCOperationType::kDebt, "");
  debt.debt_type = OneCDebtType::kDebit;
  debt.currency = "usdt";
  backup.operations.push_back(debt);

  const core::Result<CataloguePlan> plan = PlanCatalogues(backup);
  ASSERT_TRUE(plan) << plan.error().message;
  // The unused currency 999 is not needed.
  EXPECT_EQ(plan->currencies,
            (std::map<OneCRef, core::CurrencyCode>{
                {"rub", kRub}, {"usdt", core::CurrencyCode("USDT")}}));

  backup.wallets.push_back({.ref = "w2", .name = "Старый", .currency = "xxx"});
  const core::Result<CataloguePlan> unknown = PlanCatalogues(backup);
  ASSERT_FALSE(unknown);
  EXPECT_EQ(unknown.error().code, core::ErrorCode::kInvalidArgument);
  EXPECT_EQ(unknown.error().message,
            "the backup: the currency '?' (code '999') is not known");
}

TEST(CataloguePlanTest, WalletsBecomeAccountsUnusedOnesArchived) {
  OneCBackup backup = WithRubles();
  backup.wallets.push_back(
      {.ref = "w1", .name = "Карта ", .currency = "rub", .expenses = true});
  backup.wallets.push_back({.ref = "w2", .name = "Старая", .currency = "rub"});
  backup.wallets.push_back({
      .ref = "w3",
      .name = "Удалённая",
      .currency = "rub",
      .deleted = true,
      .debts = true,
  });

  const core::Result<CataloguePlan> plan = PlanCatalogues(backup);
  ASSERT_TRUE(plan) << plan.error().message;
  EXPECT_EQ(
      plan->accounts,
      (std::vector<PlannedAccount>{
          {.wallet = "w1", .name = "Карта", .currency = kRub},
          {.wallet = "w2", .name = "Старая", .currency = kRub, .archive = true},
          {.wallet = "w3",
           .name = "Удалённая",
           .currency = kRub,
           .archive = true},
      }));
  EXPECT_EQ(plan->notes,
            (std::vector<std::string>{
                "Wallet 'Старая' is archived: it is offered for no "
                "operation type",
                "Wallet 'Удалённая' is archived: it is marked for deletion",
            }));

  backup.wallets.push_back({.ref = "w4", .name = "Карта", .currency = "rub"});
  const core::Result<CataloguePlan> twice = PlanCatalogues(backup);
  ASSERT_FALSE(twice);
  EXPECT_EQ(twice.error().message, "the backup: two wallets are named 'Карта'");
}

TEST(CataloguePlanTest, FoldersBecomeGroupsAndMergedCategories) {
  OneCBackup backup = WithRubles();
  backup.categories = {
      Folder("food", "", "Еда"),
      Item("shop", "food", "Продукты", true),
      Item("cafe", "food", "Кафе", true),
      Folder("car", "", "Транспорт"),
      Folder("auto", "car", "Авто"),
      Item("fuel", "auto", "Бензин", true),
      Item("wash", "auto", "Стоянка", true),
      Item("taxi", "car", "Такси", true),
      Item("gift", "", "Подарки", false, true),
  };
  // A document on the level-1 folder itself.
  backup.operations.push_back(Op("o1", OneCOperationType::kExpense, "car"));

  const core::Result<CataloguePlan> plan = PlanCatalogues(backup);
  ASSERT_TRUE(plan) << plan.error().message;
  EXPECT_EQ(plan->categories,
            (std::vector<PlannedCategory>{
                Category("Opening balance", kIncome),
                Category("Debt written off", kExpense),
                Category("Debt credited", kIncome),
                Group("Еда", kExpense),        // 3
                Group("Транспорт", kExpense),  // 4
                Category("Подарки", kIncome),
                Category("Продукты", kExpense, 3),
                Category("Кафе", kExpense, 3),
                Category("Авто", kExpense, 4),  // 8
                Category("Такси", kExpense, 4),
                Category("Транспорт (other)", kExpense, 4),  // 10
            }));
  EXPECT_EQ(plan->opening_balance, 0U);
  EXPECT_EQ(plan->debt_written_off, 1U);
  EXPECT_EQ(plan->debt_credited, 2U);
  EXPECT_EQ(plan->category_of.at({"fuel", kExpense}), 8U);
  EXPECT_EQ(plan->category_of.at({"wash", kExpense}), 8U);
  EXPECT_EQ(plan->category_of.at({"auto", kExpense}), 8U);
  EXPECT_EQ(plan->category_of.at({"car", kExpense}), 10U);
  EXPECT_EQ(plan->category_of.at({"gift", kIncome}), 5U);
  EXPECT_FALSE(plan->category_of.contains({"food", kExpense}));
  EXPECT_EQ(plan->notes,
            (std::vector<std::string>{
                "Folder 'Авто' became one category with the categories in "
                "it: 'Бензин', 'Стоянка'",
                "Documents on the folder 'Транспорт' itself go to the "
                "category 'Транспорт (other)'",
            }));
}

TEST(CataloguePlanTest, MixedKindsAreSplit) {
  OneCBackup backup = WithRubles();
  backup.categories = {
      Folder("work", "", "Работа", true, true),
      Item("salary", "work", "Зарплата", false, true),
      Item("tax", "work", "Налоги", true),
      Folder("side", "work", "Подработка", true, true),
      Item("fee", "side", "Гонорар", false, true),
      Item("tools", "side", "Оборудование", true),
  };

  const core::Result<CataloguePlan> plan = PlanCatalogues(backup);
  ASSERT_TRUE(plan) << plan.error().message;
  const std::vector<PlannedCategory> own(plan->categories.begin() + kFirstOwn,
                                         plan->categories.end());
  EXPECT_EQ(own, (std::vector<PlannedCategory>{
                     Group("Работа", kExpense),          // 3
                     Group("Работа (income)", kIncome),  // 4
                     Category("Зарплата", kIncome, 4),
                     Category("Налоги", kExpense, 3),
                     Category("Подработка", kExpense, 3),  // 7
                     Category("Подработка (income)", kIncome, 4),
                 }));
  EXPECT_EQ(plan->category_of.at({"fee", kIncome}), 8U);
  EXPECT_EQ(plan->category_of.at({"tools", kExpense}), 7U);
  EXPECT_EQ(plan->notes,
            (std::vector<std::string>{
                "Folder 'Подработка' became one category with the "
                "categories in it: 'Гонорар', 'Оборудование'",
                "Group 'Работа' has both expenses and incomes: split into "
                "'Работа' and 'Работа (income)'",
                "Category 'Подработка' has both expenses and incomes: split "
                "into 'Подработка' and 'Подработка (income)'",
            }));
}

TEST(CataloguePlanTest, ATakenNameGetsItsGroupsName) {
  OneCBackup backup = WithRubles();
  backup.categories = {
      Folder("a", "", "Дом"),       Item("a1", "a", "Прочее", true),
      Folder("b", "", "Авто"),      Item("b1", "b", "Прочее", true),
      Item("b2", "b", "Дом", true),
  };

  const core::Result<CataloguePlan> plan = PlanCatalogues(backup);
  ASSERT_TRUE(plan) << plan.error().message;
  const std::vector<PlannedCategory> own(plan->categories.begin() + kFirstOwn,
                                         plan->categories.end());
  EXPECT_EQ(own, (std::vector<PlannedCategory>{
                     Group("Дом", kExpense),
                     Group("Авто", kExpense),
                     Category("Прочее", kExpense, 3),
                     Category("Прочее (Авто)", kExpense, 4),
                     Category("Дом (Авто)", kExpense, 4),
                 }));
  EXPECT_EQ(plan->notes,
            (std::vector<std::string>{
                "Category 'Прочее' in 'Авто' is renamed 'Прочее (Авто)': "
                "the name is taken",
                "Category 'Дом' in 'Авто' is renamed 'Дом (Авто)': the name "
                "is taken",
            }));
}

// An item without a kind is imported only if a document uses it.
TEST(CataloguePlanTest, AnItemWithoutAKindTakesItsDocumentsKind) {
  OneCBackup backup = WithRubles();
  backup.categories = {
      Folder("f", "", "Разное"),
      Item("used", "f", "Используется", false),
      Item("unused", "f", "Пустая", false),
  };
  backup.operations.push_back(Op("o1", OneCOperationType::kExpense, "used"));

  const core::Result<CataloguePlan> plan = PlanCatalogues(backup);
  ASSERT_TRUE(plan) << plan.error().message;
  ASSERT_EQ(plan->categories.size(), kFirstOwn + 2);
  EXPECT_EQ(plan->categories.back(), Category("Используется", kExpense, 3));
  EXPECT_EQ(plan->notes,
            (std::vector<std::string>{
                "Category 'Пустая' is neither for expenses nor for incomes "
                "and no document uses it: not imported",
            }));
}

TEST(CataloguePlanTest, RefusesCataloguesThatDoNotFit) {
  const auto error = [](const OneCBackup& backup) {
    const core::Result<CataloguePlan> plan = PlanCatalogues(backup);
    return plan ? std::string("(no error)") : plan.error().message;
  };
  OneCBackup root_twice = WithRubles();
  root_twice.categories = {
      Folder("a", "", "Дом"),
      Item("a1", "a", "Свет", true),
      Item("b", "", "Дом", true),
  };
  EXPECT_EQ(error(root_twice),
            "the backup: the name 'Дом' is used twice at the top level of "
            "the categories");

  OneCBackup orphan = WithRubles();
  orphan.categories = {Item("a1", "lost", "Свет", true)};
  EXPECT_EQ(error(orphan),
            "the backup: the category 'Свет' has an unknown parent");

  OneCBackup loop = WithRubles();
  loop.categories = {Folder("a", "b", "А"), Folder("b", "a", "Б")};
  EXPECT_EQ(error(loop), "the backup: the category 'А' is nested in a loop");

  OneCBackup unknown = WithRubles();
  unknown.operations.push_back(Op("o1", OneCOperationType::kExpense, "gone"));
  EXPECT_EQ(error(unknown),
            "the backup: the operation o1 is on the category gone, which is "
            "not in the backup");

  OneCBackup people = WithRubles();
  people.people = {
      {.ref = "p1", .name = "Анна"},
      {.ref = "p2", .name = "Анна"},
  };
  EXPECT_EQ(error(people), "the backup: two people are named 'Анна'");
}

TEST(CataloguePlanTest, DocumentsUseCategoriesByTheirPosting) {
  const std::map<OneCRef, const OneCCategory*> none;
  const OneCCategory food = Item("food", "", "Еда", true);
  const OneCCategory salary = Item("salary", "", "Зарплата", false, true);
  const std::map<OneCRef, const OneCCategory*> categories = {
      {"food", &food},
      {"salary", &salary},
  };
  const auto kind = [&](const OneCOperation& op,
                        const OneCOperation* basis = nullptr) {
    return CategoryKindOf(op, basis, categories);
  };

  const OneCOperation income = Op("i", OneCOperationType::kIncome, "salary");
  EXPECT_EQ(kind(income), kIncome);
  // A Доход on an expense category is a refund there.
  EXPECT_EQ(kind(Op("r", OneCOperationType::kIncome, "food")), kExpense);
  EXPECT_EQ(kind(Op("e", OneCOperationType::kExpense, "food")), kExpense);
  // A Сторно books like its Основание.
  EXPECT_EQ(kind(Op("s", OneCOperationType::kReversal, "salary"), &income),
            kIncome);
  EXPECT_EQ(kind(Op("s", OneCOperationType::kReversal, "food")), kExpense);
  // Without the category, a Доход is an income.
  EXPECT_EQ(CategoryKindOf(Op("r", OneCOperationType::kIncome, "food"), nullptr,
                           none),
            kIncome);
}

TEST(CataloguePlanTest, DebtDocumentsUseACategoryOnlyWithoutMoney) {
  const OneCCategory food = Item("food", "", "Еда", true);
  const OneCCategory salary = Item("salary", "", "Зарплата", false, true);
  const std::map<OneCRef, const OneCCategory*> categories = {
      {"food", &food},
      {"salary", &salary},
  };
  const auto kind = [&](const OneCOperation& op) {
    return CategoryKindOf(op, nullptr, categories);
  };

  OneCOperation write_off = Op("w", OneCOperationType::kDebt, "food");
  write_off.debt_type = OneCDebtType::kWriteOff;
  EXPECT_EQ(kind(write_off), kExpense);
  write_off.amount.hundredths = -100;  // the opposite kind
  EXPECT_EQ(kind(write_off), kIncome);
  OneCOperation accrual = Op("a", OneCOperationType::kDebt, "salary");
  accrual.debt_type = OneCDebtType::kAccrual;
  EXPECT_EQ(kind(accrual), kIncome);
  accrual.category.clear();
  EXPECT_EQ(kind(accrual), std::nullopt);

  // Posting does not read these documents' Статья.
  OneCOperation debit = Op("d", OneCOperationType::kDebt, "food");
  debit.debt_type = OneCDebtType::kDebit;
  EXPECT_EQ(kind(debit), std::nullopt);
  EXPECT_EQ(kind(Op("t", OneCOperationType::kTransfer, "food")), std::nullopt);
}

}  // namespace
}  // namespace mymoney::importer

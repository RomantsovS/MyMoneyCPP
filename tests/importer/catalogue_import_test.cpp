#include "importer/catalogue_import.h"

#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/services_test_base.h"
#include "core/test_util.h"
#include "importer/catalogue_plan.h"

namespace mymoney::importer {
namespace {

using core::CategoryKind;
constexpr core::CurrencyCode kRub("RUB");

class CatalogueImportTest : public core::test::ServicesTestBase {
 protected:
  CatalogueServices Services() {
    return {
        .currencies = &currencies_,
        .accounts = &account_service_,
        .categories = &category_service_,
        .people = &person_service_,
        .labels = &label_service_,
    };
  }

  // Rubles are missing; euros exist (the fixture adds EUR and USD).
  static CataloguePlan APlan() {
    CataloguePlan plan;
    plan.currencies = {{"rub", kRub}, {"eur", core::test::kEur}};
    plan.accounts = {
        {.wallet = "w1", .name = "Карта", .currency = kRub},
        {
            .wallet = "w2",
            .name = "Старый",
            .currency = core::test::kEur,
            .archive = true,
        },
    };
    plan.categories = {
        {
            .name = "Еда",
            .kind = CategoryKind::kExpense,
            .is_group = true,
            .group = std::nullopt,
        },
        {
            .name = "Кафе",
            .kind = CategoryKind::kExpense,
            .is_group = false,
            .group = 0,
        },
        {
            .name = "Подарки",
            .kind = CategoryKind::kIncome,
            .is_group = false,
            .group = std::nullopt,
        },
    };
    plan.people = {{.ref = "p1", .name = "Анна"}};
    plan.labels = {{.ref = "l1", .name = "Отпуск"}};
    return plan;
  }
};

TEST_F(CatalogueImportTest, WritesThePlanThroughTheServices) {
  const core::Result<ImportedCatalogues> imported =
      WriteCatalogues(APlan(), Services());
  ASSERT_TRUE(imported) << imported.error().message;

  EXPECT_EQ(currencies_.Get(kRub)->minor_digits(), 2);
  EXPECT_EQ(imported->currencies.at("rub"), kRub);

  const core::Account& card = imported->accounts.at("w1");
  EXPECT_EQ(card.name, "Карта");
  EXPECT_EQ(card.currency, kRub);
  EXPECT_EQ(imported->to_archive,
            (std::vector<core::AccountId>{imported->accounts.at("w2").id}));
  // Archived only after the documents: not yet.
  EXPECT_FALSE(accounts_.Get(imported->accounts.at("w2").id)->archived);

  ASSERT_EQ(imported->categories.size(), 3U);
  const core::Category cafe =
      categories_.Get(imported->categories.at(1)).value();
  EXPECT_EQ(cafe.name, "Кафе");
  EXPECT_EQ(cafe.parent_id, imported->categories.at(0));
  EXPECT_TRUE(categories_.Get(imported->categories.at(0))->is_group);
  EXPECT_EQ(categories_.Get(imported->categories.at(2))->kind,
            CategoryKind::kIncome);

  EXPECT_EQ(persons_.Get(imported->people.at("p1"))->name, "Анна");
  EXPECT_EQ(labels_.Get(imported->labels.at("l1"))->name, "Отпуск");
}

// The services' rules still apply: the first error stops the import.
TEST_F(CatalogueImportTest, AServiceErrorStopsIt) {
  AddCategory("Подарки", CategoryKind::kExpense);
  const core::Result<ImportedCatalogues> imported =
      WriteCatalogues(APlan(), Services());
  ASSERT_FALSE(imported);
  EXPECT_EQ(imported.error().code, core::ErrorCode::kRuleViolation);
}

}  // namespace
}  // namespace mymoney::importer

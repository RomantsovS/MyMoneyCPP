#include "importer/import_service.h"

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/error.h"
#include "core/money.h"
#include "core/person.h"
#include "core/services_test_base.h"
#include "importer/backup_fixture.h"
#include "importer/import_report.h"

// ADR-0026: the whole import - read, map, write, check, archive.

namespace mymoney::importer {
namespace {

constexpr core::CurrencyCode kRubCode("RUB");

class ImportServiceTest : public core::test::ServicesTestBase {
 protected:
  core::Result<ImportSummary> Import(const std::string& xml) {
    return ImportOneCBackup(xml,
                            {
                                .currencies = &currencies_,
                                .accounts = &accounts_,
                                .categories = &categories_,
                                .persons = &persons_,
                                .labels = &labels_,
                                .operations = &operations_,
                                .account_service = &account_service_,
                                .category_service = &category_service_,
                                .operation_service = &operation_service_,
                                .person_service = &person_service_,
                                .debt_service = &debt_service_,
                                .label_service = &label_service_,
                            },
                            {
                                .documents =
                                    [&](std::size_t done, std::size_t total) {
                                      progress_.emplace_back(done, total);
                                    },
                                .checking = [&] { ++checks_; },
                            });
  }

  std::vector<std::pair<std::size_t, std::size_t>> progress_;
  int checks_ = 0;
};

TEST_F(ImportServiceTest, ImportsChecksAndSummarises) {
  // A second wallet offered for no operation type is archived.
  const std::string xml = test::Backup(
      test::Catalogues() +
      test::Row("CatalogObject.Кошельки",
                {
                    {"Ref", "20000000-0000-0000-0000-000000000002"},
                    {"DeletionMark", "false"},
                    {"Code", "Старая карта"},
                    {"Валюта", test::kRub},
                    {"МинимальныйОстаток", "0"},
                    {"ОперацииРасход", "false"},
                    {"ОперацииДоход", "false"},
                    {"ОперацииПеревод", "false"},
                    {"ОперацииДолги", "false"},
                }) +
      test::Operation({
          {"ОбщиеЗатраты", "false"},
          {"СуммаОбщиеЗатраты", "0"},
          {"СуммаДолг", "0"},
      }));

  const core::Result<ImportSummary> summary = Import(xml);
  ASSERT_TRUE(summary) << summary.error().message;
  EXPECT_EQ(summary->documents, 1U);
  EXPECT_EQ(summary->operations, 1U);
  EXPECT_EQ(summary->accounts, 2U);
  EXPECT_EQ(summary->archived, 1U);
  EXPECT_EQ(summary->people, 1U);
  EXPECT_EQ(summary->labels, 1U);
  EXPECT_EQ(summary->report.Summary(), "Catalogues changed: 1\n");

  const core::Account card = accounts_.GetByName("Карта").value();
  EXPECT_EQ(balance_service_.GetBalance(card.id).value(),
            core::Money(-123450, kRubCode));
  EXPECT_FALSE(card.archived);
  EXPECT_TRUE(accounts_.GetByName("Старая карта")->archived);
  EXPECT_EQ(progress_.back(), std::make_pair(std::size_t{1}, std::size_t{1}));
  EXPECT_EQ(checks_, 1);
}

// ADR-0026, item 2: only into an empty database.
TEST_F(ImportServiceTest, RefusesADatabaseThatIsNotEmpty) {
  ASSERT_TRUE(person_service_.Create("Анна"));

  const core::Result<ImportSummary> summary = Import(test::SimpleBackup());
  ASSERT_FALSE(summary);
  EXPECT_EQ(summary.error().code, core::ErrorCode::kRuleViolation);
  EXPECT_EQ(summary.error().message,
            "the database is not empty: the old app's backup is imported "
            "into a new database file");
  EXPECT_EQ(checks_, 0);
}

TEST_F(ImportServiceTest, ABackupThatDoesNotFitStopsBeforeWriting) {
  const core::Result<ImportSummary> summary = Import(test::Backup(
      test::Catalogues() +
      test::Operation({{"ОбщиеЗатраты", "false"}, {"Статья", test::kNoRef}})));
  ASSERT_FALSE(summary);
  EXPECT_EQ(summary.error().code, core::ErrorCode::kInvalidArgument);
  EXPECT_TRUE(accounts_.List()->empty());
  EXPECT_TRUE(categories_.List()->empty());
}

}  // namespace
}  // namespace mymoney::importer

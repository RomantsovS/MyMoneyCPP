#include "importer/import_report.h"

#include <gtest/gtest.h>

namespace mymoney::importer {
namespace {

TEST(ImportReportTest, SummarisesAndGroupsByRule) {
  const ImportReport report{
      .entries =
          {
              {
                  .rule = ReportRule::kSkipped,
                  .document = "2020-01-05 Расход 0.00 RUB",
                  .what = "an expense of zero",
              },
              {
                  .rule = ReportRule::kCatalogue,
                  .document = "",
                  .what = "Wallet 'Old' is archived",
              },
              {
                  .rule = ReportRule::kSkipped,
                  .document = "2020-02-01 Перевод 5.00 RUB",
                  .what = "a transfer from a wallet to itself",
              },
          },
  };
  EXPECT_EQ(report.Summary(),
            "Catalogues changed: 1\n"
            "Skipped (changes nothing): 2\n");
  EXPECT_EQ(report.Text(),
            "Catalogues changed: 1\n"
            "Skipped (changes nothing): 2\n"
            "\n"
            "Catalogues changed\n"
            "- Wallet 'Old' is archived\n"
            "\n"
            "Skipped (changes nothing)\n"
            "- 2020-01-05 Расход 0.00 RUB: an expense of zero\n"
            "- 2020-02-01 Перевод 5.00 RUB: a transfer from a wallet to "
            "itself\n");
}

TEST(ImportReportTest, AnEmptyReportIsEmpty) {
  EXPECT_EQ(ImportReport{}.Text(), "");
}

}  // namespace
}  // namespace mymoney::importer

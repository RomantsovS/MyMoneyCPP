// The import command (ADR-0026): progress, summary, report file, and all or
// nothing in a real SQLite database.

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "cli/command_table.h"
#include "cli/context.h"
#include "core/test_util.h"
#include "importer/backup_fixture.h"
#include "storage/app_services.h"
#include "storage/storage.h"

namespace mymoney::cli {
namespace {

class ImportCommandTest : public ::testing::Test {
 protected:
  ImportCommandTest() {
    context_.progress = [this](std::string_view line) {
      progress_.emplace_back(line);
    };
  }

  RunResult Run(std::initializer_list<std::string_view> arguments) {
    const std::vector<std::string_view> list(arguments);
    return cli::Run(list, context_);
  }

  std::string Ok(std::initializer_list<std::string_view> arguments) {
    const RunResult result = Run(arguments);
    EXPECT_EQ(result.exit_code, kExitOk) << result.error;
    return result.output;
  }

  std::string Error(std::initializer_list<std::string_view> arguments) {
    const RunResult result = Run(arguments);
    EXPECT_EQ(result.exit_code, kExitError) << result.output;
    return result.error;
  }

  // A file in the test's temporary folder, removed first.
  static std::string TempPath(std::string_view name) {
    std::string path = ::testing::TempDir() + std::string(name);
    std::filesystem::remove(path);
    return path;
  }

  static std::string WriteBackup(const std::string& xml) {
    std::string path = TempPath("backup.xml");
    std::ofstream(path, std::ios::binary) << xml;
    return path;
  }

  static std::string ReadText(const std::string& path) {
    std::ostringstream text;
    text << std::ifstream(path, std::ios::binary).rdbuf();
    return text.str();
  }

  storage::AppServices services_{storage::OpenStorage(":memory:").value()};
  Context context_ = MakeContext(services_, core::test::Date(2026, 12, 21));
  std::vector<std::string> progress_;
};

TEST_F(ImportCommandTest, ImportsTheBackupAndWritesTheReport) {
  const std::string backup = WriteBackup(importer::test::SimpleBackup());
  const std::string report = TempPath("old.import.txt");

  EXPECT_EQ(Ok({"import", backup, "--report", report}),
            "Imported 2 documents of the old app as 2 operations.\n"
            "1 account (0 archived), 4 categories in 0 groups, 1 person, 1 "
            "label.\n"
            "The balances and the report match the old app's registers.\n"
            "Report: " +
                report + " (empty: nothing was changed on the way)\n");
  EXPECT_EQ(progress_, (std::vector<std::string>{
                           "Reading " + backup + " ...",
                           "Imported 2 of 2 documents (100%)",
                           "Checking against the old app's registers ...",
                       }));
  EXPECT_TRUE(std::filesystem::exists(report));
  EXPECT_EQ(ReadText(report), "");
  EXPECT_EQ(Ok({"balance", "Карта"}), "Карта  8765.50 RUB\n");
}

TEST_F(ImportCommandTest, PutsTheReportNextToTheDatabase) {
  context_.database_path = TempPath("mymoney.sqlite");
  const std::string report = TempPath("mymoney.sqlite.import.txt");

  EXPECT_NE(Ok({"import", WriteBackup(importer::test::SimpleBackup())})
                .find("Report: " + report),
            std::string::npos);
  EXPECT_TRUE(std::filesystem::exists(report));
}

TEST_F(ImportCommandTest, RefusesADatabaseThatIsNotEmpty) {
  Ok({"currency", "add", "RUB", "--digits", "2"});
  Ok({"account", "add", "Card", "--currency", "RUB"});
  const std::string report = TempPath("refused.import.txt");

  EXPECT_EQ(Error({"import", WriteBackup(importer::test::SimpleBackup()),
                   "--report", report}),
            "error: the database is not empty: the old app's backup is "
            "imported into a new database file\n"
            "Nothing was imported.\n");
  EXPECT_FALSE(std::filesystem::exists(report));
}

// The catalogues are written before the expense fails: one transaction
// takes them back (ADR-0026, item 2).
TEST_F(ImportCommandTest, AFailureLeavesTheDatabaseAsItWas) {
  // Rubles without decimals: the expense of 1 234.50 cannot be stored.
  Ok({"currency", "add", "RUB", "--digits", "0"});
  const std::string report = TempPath("failed.import.txt");
  const std::string no_people = Ok({"people"});
  const std::string no_categories = Ok({"category", "list"});
  const std::string no_labels = Ok({"labels"});

  EXPECT_EQ(Error({"import", WriteBackup(importer::test::SimpleBackup()),
                   "--report", report}),
            "error: importing 2020-03-10 Расход 1234.50 RUB 'Карта' @Анна "
            "«Обед & кофе»: the amount 1234.50 has more decimals than RUB has "
            "(0)\n"
            "Nothing was imported.\n");
  EXPECT_EQ(Ok({"account", "list"}),
            "No accounts yet. Add one with 'account add'.\n");
  EXPECT_EQ(Ok({"people"}), no_people);
  EXPECT_EQ(Ok({"category", "list"}), no_categories);
  EXPECT_EQ(Ok({"labels"}), no_labels);
  EXPECT_FALSE(std::filesystem::exists(report));
  // The database is usable afterwards.
  Ok({"account", "add", "Card", "--currency", "RUB"});
}

}  // namespace
}  // namespace mymoney::cli

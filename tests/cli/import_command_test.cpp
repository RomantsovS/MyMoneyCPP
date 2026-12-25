// The import command (ADR-0026): progress, summary, report file, and all or
// nothing in a real SQLite database.

#include <chrono>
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
  // Named after the test, so tests that run at the same time (ctest -j) do
  // not share files.
  static std::string TempPath(std::string_view name) {
    std::string path =
        ::testing::TempDir() +
        ::testing::UnitTest::GetInstance()->current_test_info()->name() + "-" +
        std::string(name);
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

  void AddSomeData() {
    Ok({"currency", "add", "RUB", "--digits", "2"});
    Ok({"account", "add", "Card", "--currency", "RUB"});
  }

  storage::AppServices services_{storage::OpenStorage(":memory:").value()};
  Context context_ = MakeContext(services_, core::test::Date(2026, 12, 21));
  std::vector<std::string> progress_;
};

TEST_F(ImportCommandTest, ImportsTheBackupAndWritesTheReport) {
  // An empty database is imported into without a question.
  context_.confirm = [](std::string_view /*question*/) {
    ADD_FAILURE() << "an empty database must not be asked about";
    return false;
  };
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

// Without a terminal nobody can answer: a database with data is refused
// unless --replace says yes in advance (ADR-0026 amendment).
TEST_F(ImportCommandTest, WithoutATerminalADatabaseWithDataIsRefused) {
  AddSomeData();
  const std::string report = TempPath("refused.import.txt");

  EXPECT_EQ(Error({"import", WriteBackup(importer::test::SimpleBackup()),
                   "--report", report}),
            "error: the database already has data (1 account, 1 currency): "
            "add --replace to delete it, or import into a new file with --db "
            "FILE\n"
            "Nothing was imported.\n");
  EXPECT_FALSE(std::filesystem::exists(report));
  EXPECT_TRUE(services_.accounts()->GetByName("Card"));
}

TEST_F(ImportCommandTest, AsksBeforeReplacingAndANoKeepsTheData) {
  AddSomeData();
  std::vector<std::string> questions;
  context_.confirm = [&](std::string_view question) {
    questions.emplace_back(question);
    return false;
  };

  EXPECT_EQ(Ok({"import", WriteBackup(importer::test::SimpleBackup()),
                "--report", TempPath("declined.import.txt")}),
            "Nothing was imported.\n");
  EXPECT_EQ(questions, (std::vector<std::string>{
                           "The database already has data:\n"
                           "1 account, 1 currency.\n"
                           "Delete all of it and import the backup? [y/N] ",
                       }));
  EXPECT_TRUE(services_.accounts()->GetByName("Card"));
}

TEST_F(ImportCommandTest, AYesReplacesTheDataAndKeepsACopy) {
  AddSomeData();
  context_.database_path = TempPath("replaced.sqlite");
  context_.now = std::chrono::local_days(core::test::Date(2026, 12, 21)) +
                 std::chrono::hours(15) + std::chrono::minutes(30) +
                 std::chrono::seconds(5);
  const std::string copy =
      TempPath("replaced.sqlite.before-import-2026-12-21-153005.sqlite");
  context_.confirm = [](std::string_view /*question*/) { return true; };

  const std::string output = Ok({
      "import",
      WriteBackup(importer::test::SimpleBackup()),
      "--report",
      TempPath("replaced.import.txt"),
  });
  EXPECT_TRUE(
      output.ends_with("The data that was there before is in " + copy + "\n"))
      << output;
  EXPECT_FALSE(services_.accounts()->GetByName("Card"));
  EXPECT_EQ(Ok({"balance", "Карта"}), "Карта  8765.50 RUB\n");
  // The copy holds the data as it was.
  storage::AppServices before(storage::OpenStorage(copy).value());
  EXPECT_TRUE(before.accounts()->GetByName("Card"));
  EXPECT_FALSE(before.accounts()->GetByName("Карта"));
}

TEST_F(ImportCommandTest, ReplaceAnswersYesInAdvance) {
  AddSomeData();
  context_.confirm = [](std::string_view /*question*/) {
    ADD_FAILURE() << "--replace must not ask";
    return false;
  };

  const std::string output = Ok({
      "import",
      WriteBackup(importer::test::SimpleBackup()),
      "--report",
      TempPath("replace.import.txt"),
      "--replace",
  });
  // A database without a file (":memory:" here) gets no copy.
  EXPECT_EQ(output.find("before"), std::string::npos) << output;
  EXPECT_EQ(Ok({"balance", "Карта"}), "Карта  8765.50 RUB\n");
}

// The report cannot be written after everything else is: one transaction
// takes the deletion and the import back, and the copy goes too.
TEST_F(ImportCommandTest, AFailureLeavesTheDatabaseAsItWas) {
  AddSomeData();
  context_.database_path = TempPath("failed.sqlite");
  const std::string copy =
      TempPath("failed.sqlite.before-import-1970-01-01-000000.sqlite");
  const std::string report =
      ::testing::TempDir() + "no-such-folder/failed.import.txt";

  EXPECT_EQ(
      Error({"import", WriteBackup(importer::test::SimpleBackup()), "--report",
             report, "--replace"}),
      "error: cannot write the file '" + report + "'\nNothing was imported.\n");
  EXPECT_TRUE(services_.accounts()->GetByName("Card"));
  EXPECT_FALSE(services_.accounts()->GetByName("Карта"));
  EXPECT_EQ(services_.Contents()->currencies, 1);
  EXPECT_FALSE(std::filesystem::exists(copy));
  // The database is usable afterwards.
  Ok({"account", "add", "Cash", "--currency", "RUB"});
}

}  // namespace
}  // namespace mymoney::cli

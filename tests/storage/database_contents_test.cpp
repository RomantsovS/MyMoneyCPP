#include "storage/database_contents.h"

#include <filesystem>
#include <string>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "storage/app_services.h"
#include "storage/storage.h"

// Replacing a database's data (ADR-0026 amendment): what it holds, deleting
// all of it, and a copy first.

namespace mymoney::storage {
namespace {

constexpr core::CurrencyCode kEur("EUR");

class DatabaseContentsTest : public ::testing::Test {
 protected:
  void AddSomeData() {
    ASSERT_TRUE(
        app_.currencies()->Add(core::Currency::Create(kEur, 2).value()));
    ASSERT_TRUE(app_.account_service()->Create(
        {.name = "Card", .currency = kEur, .allow_negative = false}));
    ASSERT_TRUE(app_.person_service()->Create("Anna"));
    ASSERT_TRUE(app_.label_service()->Create("Trip"));
  }

  static std::string TempPath(const std::string& name) {
    std::string path = ::testing::TempDir() + name;
    std::filesystem::remove(path);
    return path;
  }

  AppServices app_{OpenStorage(":memory:").value()};
};

TEST_F(DatabaseContentsTest, CountsWhatTheDatabaseHolds) {
  EXPECT_TRUE(app_.Contents()->IsEmpty());
  AddSomeData();

  EXPECT_EQ(app_.Contents().value(), (DatabaseContents{.accounts = 1,
                                                       .operations = 0,
                                                       .categories = 0,
                                                       .people = 1,
                                                       .labels = 1,
                                                       .currencies = 1,
                                                       .exchange_rates = 0,
                                                       .settings = 0}));
}

TEST_F(DatabaseContentsTest, DeletesAllDataAndStartsIdsAgain) {
  AddSomeData();
  ASSERT_TRUE(app_.InTransaction([&] { return app_.DeleteAllData(); }));

  EXPECT_TRUE(app_.Contents()->IsEmpty());
  // The schema stays: the database works as a new one, ids from 1.
  ASSERT_TRUE(app_.currencies()->Add(core::Currency::Create(kEur, 2).value()));
  EXPECT_EQ(
      app_.account_service()
          ->Create({.name = "Card", .currency = kEur, .allow_negative = false})
          ->id,
      core::AccountId(1));
}

TEST_F(DatabaseContentsTest, CopiesTheDatabaseToANewFile) {
  AddSomeData();
  const std::string path = TempPath("contents-copy.sqlite");

  ASSERT_TRUE(app_.CopyTo(path));
  AppServices copy(OpenStorage(path).value());
  EXPECT_EQ(copy.Contents().value(), app_.Contents().value());
  EXPECT_TRUE(copy.accounts()->GetByName("Card"));

  // Never over an existing file, and not inside a transaction.
  const core::Status again = app_.CopyTo(path);
  ASSERT_FALSE(again);
  EXPECT_EQ(again.error().message,
            "cannot copy the database: '" + path + "' exists");
  const core::Status in_transaction = app_.InTransaction(
      [&] { return app_.CopyTo(TempPath("contents-copy-2.sqlite")); });
  ASSERT_FALSE(in_transaction);
  EXPECT_EQ(in_transaction.error().message,
            "cannot copy the database while a transaction is open");
}

}  // namespace
}  // namespace mymoney::storage

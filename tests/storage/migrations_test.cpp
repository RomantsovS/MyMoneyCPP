#include "storage/migrations.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/operation.h"
#include "core/strong_id.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"
#include "storage/sqlite_account_repository.h"
#include "storage/sqlite_category_repository.h"
#include "storage/sqlite_currency_repository.h"
#include "storage/sqlite_operation_repository.h"
#include "storage/storage.h"

namespace mymoney::storage {
namespace {

bool TableExists(sqlite::Database& db, const std::string& name) {
  sqlite::Statement select =
      db.Prepare("SELECT COUNT(*) FROM sqlite_schema WHERE name = ?1", name)
          .value();
  EXPECT_TRUE(select.Step().value());
  return select.Column<std::int64_t>(0) == 1;
}

constexpr std::array<MigrationScript, 2> kTwoScripts{
    MigrationScript{.version = 1,
                    .name = "0001_first.sql",
                    .sql = "CREATE TABLE first (x INTEGER);"},
    MigrationScript{.version = 2,
                    .name = "0002_second.sql",
                    .sql = "CREATE TABLE second (y INTEGER);"},
};

class MigrationsTest : public ::testing::Test {
 protected:
  sqlite::Database db_ = sqlite::Database::Open(":memory:").value();
};

TEST(EmbeddedMigrationsTest, NewDatabaseGetsTheNewestSchema) {
  sqlite::Database db = OpenStorage(":memory:").value();

  EXPECT_EQ(SchemaVersion(db),
            static_cast<int>(EmbeddedMigrationScripts().size()));
  EXPECT_TRUE(TableExists(db, "movement"));
}

TEST_F(MigrationsTest, AppliesAllScriptsToANewDatabase) {
  ASSERT_TRUE(ApplyMigrations(db_, kTwoScripts));

  EXPECT_EQ(SchemaVersion(db_), 2);
  EXPECT_TRUE(TableExists(db_, "first"));
  EXPECT_TRUE(TableExists(db_, "second"));
}

TEST_F(MigrationsTest, AppliesOnlyMissingScripts) {
  ASSERT_TRUE(ApplyMigrations(db_, std::span(kTwoScripts).first(1)));
  EXPECT_EQ(SchemaVersion(db_), 1);

  // Script 1 would fail if it ran again ("table first already exists").
  ASSERT_TRUE(ApplyMigrations(db_, kTwoScripts));
  EXPECT_EQ(SchemaVersion(db_), 2);
}

TEST_F(MigrationsTest, RunningAgainChangesNothing) {
  ASSERT_TRUE(ApplyMigrations(db_, kTwoScripts));
  ASSERT_TRUE(ApplyMigrations(db_, kTwoScripts));

  EXPECT_EQ(SchemaVersion(db_), 2);
}

TEST_F(MigrationsTest, RefusesADatabaseFromANewerApp) {
  ASSERT_TRUE(db_.Execute("PRAGMA user_version = 3"));

  const core::Status status = ApplyMigrations(db_, kTwoScripts);

  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code, core::ErrorCode::kStorage);
}

TEST_F(MigrationsTest, FailingScriptLeavesNoTrace) {
  const std::array<MigrationScript, 2> scripts{
      kTwoScripts.front(),
      MigrationScript{.version = 2,
                      .name = "0002_broken.sql",
                      .sql = "CREATE TABLE second (y INTEGER); NOT SQL;"},
  };

  ASSERT_FALSE(ApplyMigrations(db_, scripts));

  // Script 1 is applied; script 2 is rolled back completely - including its
  // first statement and the version update.
  EXPECT_EQ(SchemaVersion(db_), 1);
  EXPECT_TRUE(TableExists(db_, "first"));
  EXPECT_FALSE(TableExists(db_, "second"));
}

bool ForeignKeysOn(sqlite::Database& db) {
  sqlite::Statement pragma = db.Prepare("PRAGMA foreign_keys").value();
  EXPECT_TRUE(pragma.Step().value());
  return pragma.Column<bool>(0);
}

TEST(EmbeddedMigrationsTest, ForeignKeysAreOnAfterOpening) {
  sqlite::Database db = OpenStorage(":memory:").value();

  EXPECT_TRUE(ForeignKeysOn(db));
}

// Scripts run with foreign keys off (so a table can be rebuilt), but a script
// that leaves a broken reference is still refused.
TEST_F(MigrationsTest, ScriptThatBreaksAForeignKeyIsRolledBack) {
  ASSERT_TRUE(db_.Execute("PRAGMA foreign_keys = ON"));
  const std::array<MigrationScript, 2> scripts{
      MigrationScript{
          .version = 1,
          .name = "0001_tables.sql",
          .sql = "CREATE TABLE parent (id INTEGER PRIMARY KEY);"
                 "CREATE TABLE child (parent_id INTEGER "
                 "REFERENCES parent (id));",
      },
      MigrationScript{
          .version = 2,
          .name = "0002_orphan.sql",
          .sql = "INSERT INTO child (parent_id) VALUES (7);",
      },
  };

  const core::Status status = ApplyMigrations(db_, scripts);

  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code, core::ErrorCode::kStorage);
  EXPECT_EQ(SchemaVersion(db_), 1);
  sqlite::Statement count = db_.Prepare("SELECT COUNT(*) FROM child").value();
  ASSERT_TRUE(count.Step().value());
  EXPECT_EQ(count.Column<std::int64_t>(0), 0);
  EXPECT_TRUE(ForeignKeysOn(db_));  // restored after the failure
}

TEST_F(MigrationsTest, LeavesForeignKeysOffIfTheyWereOff) {
  ASSERT_TRUE(db_.Execute("PRAGMA foreign_keys = OFF"));

  ASSERT_TRUE(ApplyMigrations(db_, kTwoScripts));

  EXPECT_FALSE(ForeignKeysOn(db_));
}

// Migration 0004 (ADR-0020) rebuilds the currency table that accounts refer
// to: the currencies and accounts of schema 3 stay, and the new rules apply.
TEST(ExchangeRatesMigrationTest, KeepsCurrenciesAndAccounts) {
  sqlite::Database db = sqlite::Database::Open(":memory:").value();
  ASSERT_TRUE(db.Execute("PRAGMA foreign_keys = ON"));
  ASSERT_TRUE(ApplyMigrations(db, EmbeddedMigrationScripts().first(3)));
  const core::Status setup = db.Execute(R"sql(
      INSERT INTO currency (code, minor_digits) VALUES ('EUR', 2), ('JPY', 0);
      INSERT INTO account (id, name, currency) VALUES (1, 'Cash', 'JPY');
  )sql");
  ASSERT_TRUE(setup.has_value()) << setup.error().message;

  const core::Status migrated = ApplyMigrations(db, EmbeddedMigrationScripts());
  ASSERT_TRUE(migrated.has_value()) << migrated.error().message;

  SqliteCurrencyRepository currencies(&db);
  const core::CurrencyCode jpy("JPY");
  EXPECT_EQ(currencies.Get(jpy),
            core::Currency::Create(jpy, 0, core::RateSource::kAuto));
  EXPECT_EQ(currencies.List()->size(), 2U);
  SqliteAccountRepository accounts(&db);
  EXPECT_EQ(accounts.Get(core::AccountId(1))->currency, jpy);

  // Codes of 3 to 5 capital letters only.
  EXPECT_TRUE(db.Execute(
      "INSERT INTO currency (code, minor_digits) VALUES ('USDT', 2)"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO currency (code, minor_digits) VALUES ('usdt', 2)"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO currency (code, minor_digits) VALUES ('ABCDEF', 2)"));
  // account.currency refers to the new table, and foreign keys are on again.
  EXPECT_TRUE(ForeignKeysOn(db));
  EXPECT_TRUE(db.Execute(
      "INSERT INTO account (name, currency) VALUES ('Wallet', 'USDT')"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO account (name, currency) VALUES ('Card', 'GBP')"));
}

// Migration 0005 (ADR-0021): existing accounts may not go below zero.
TEST(AllowNegativeMigrationTest, ExistingAccountsWarn) {
  sqlite::Database db = sqlite::Database::Open(":memory:").value();
  ASSERT_TRUE(ApplyMigrations(db, EmbeddedMigrationScripts().first(4)));
  const core::Status setup = db.Execute(R"sql(
      INSERT INTO currency (code, minor_digits) VALUES ('EUR', 2);
      INSERT INTO account (id, name, currency) VALUES (1, 'Cash', 'EUR');
  )sql");
  ASSERT_TRUE(setup.has_value()) << setup.error().message;

  const core::Status migrated = ApplyMigrations(db, EmbeddedMigrationScripts());
  ASSERT_TRUE(migrated.has_value()) << migrated.error().message;

  SqliteAccountRepository accounts(&db);
  EXPECT_FALSE(accounts.Get(core::AccountId(1))->allow_negative);
  // 0 or 1 only.
  EXPECT_FALSE(db.Execute("UPDATE account SET allow_negative = 2"));
}

// Migration 0003 (ADR-0015) converts the data of schema 2: a category with
// children becomes a group, and its own operations move to "<name> (other)".
TEST(CategoryGroupsMigrationTest, ConvertsParentsIntoGroups) {
  sqlite::Database db = sqlite::Database::Open(":memory:").value();
  ASSERT_TRUE(ApplyMigrations(db, EmbeddedMigrationScripts().first(2)));
  const core::Status setup = db.Execute(R"sql(
      INSERT INTO currency (code, minor_digits) VALUES ('EUR', 2);
      INSERT INTO account (id, name, currency) VALUES (1, 'Cash', 'EUR');
      INSERT INTO category (id, name, kind, parent_id) VALUES
        (1, 'Food', 'expense', NULL),
        (2, 'Restaurants', 'expense', 1),
        (3, 'Home', 'expense', NULL),
        (4, 'Rent', 'expense', 3),
        (5, 'Transport', 'expense', NULL);
      INSERT INTO operation (id, date, type) VALUES
        (1, '2026-10-18', 'expense'),
        (2, '2026-10-18', 'expense'),
        (3, '2026-10-18', 'expense'),
        (4, '2026-10-18', 'expense');
      INSERT INTO movement (operation_id, account_id, category_id, amount_minor)
      VALUES (1, 1, 1, -100), (2, 1, 2, -1250), (3, 1, 4, -50000),
             (4, 1, 5, -300);
  )sql");
  ASSERT_TRUE(setup.has_value()) << setup.error().message;

  ASSERT_TRUE(ApplyMigrations(db, EmbeddedMigrationScripts()));

  SqliteCategoryRepository categories(&db);
  SqliteOperationRepository operations(&db);
  using core::CategoryId;
  EXPECT_TRUE(categories.Get(CategoryId(1)).value().is_group);   // Food
  EXPECT_FALSE(categories.Get(CategoryId(2)).value().is_group);  // Restaurants
  EXPECT_TRUE(categories.Get(CategoryId(3)).value().is_group);   // Home
  EXPECT_FALSE(categories.Get(CategoryId(5)).value().is_group);  // Transport
  // Home had no operations of its own: no "Home (other)".
  EXPECT_EQ(categories.GetByName("Home (other)").error().code,
            core::ErrorCode::kNotFound);

  const core::Result<core::Category> other =
      categories.GetByName("Food (other)");
  ASSERT_TRUE(other.has_value()) << other.error().message;
  EXPECT_EQ(other->kind, core::CategoryKind::kExpense);
  EXPECT_EQ(other->parent_id, CategoryId(1));
  EXPECT_FALSE(other->is_group);
  const core::Result<core::Operation> moved =
      operations.Get(core::OperationId(1));
  ASSERT_TRUE(moved.has_value()) << moved.error().message;
  EXPECT_EQ(moved->draft.movements().front().category_id, other->id);

  // No money was lost on the way.
  EXPECT_EQ(operations.SumMovements(core::AccountId(1), std::nullopt),
            -100 - 1250 - 50000 - 300);
}

// Migration 0006 (ADR-0022) rebuilds the operation table: every operation
// keeps its id, data and movements, and movements still follow their
// operation when it is deleted.
TEST(RefundsMigrationTest, KeepsOperationsAndTheirMovements) {
  sqlite::Database db = sqlite::Database::Open(":memory:").value();
  ASSERT_TRUE(ApplyMigrations(db, EmbeddedMigrationScripts().first(5)));
  const core::Status setup = db.Execute(R"sql(
      INSERT INTO currency (code, minor_digits) VALUES ('EUR', 2);
      INSERT INTO account (id, name, currency) VALUES (1, 'Cash', 'EUR'),
                                                      (2, 'Card', 'EUR');
      INSERT INTO category (id, name, kind) VALUES (1, 'Food', 'expense');
      INSERT INTO operation (id, date, type, comment) VALUES
        (1, '2026-10-18', 'expense', 'lunch'),
        (5, '2026-10-19', 'transfer', '');
      INSERT INTO movement (operation_id, account_id, category_id, amount_minor)
      VALUES (1, 1, 1, -1250), (5, 2, NULL, -300), (5, 1, NULL, 300);
  )sql");
  ASSERT_TRUE(setup.has_value()) << setup.error().message;

  const core::Status migrated = ApplyMigrations(db, EmbeddedMigrationScripts());
  ASSERT_TRUE(migrated.has_value()) << migrated.error().message;

  SqliteOperationRepository operations(&db);
  const core::Result<core::Operation> lunch =
      operations.Get(core::OperationId(1));
  ASSERT_TRUE(lunch.has_value()) << lunch.error().message;
  EXPECT_EQ(lunch->draft.comment(), "lunch");
  EXPECT_EQ(lunch->draft.refund_of(), std::nullopt);
  ASSERT_TRUE(operations.Get(core::OperationId(5)).has_value());
  EXPECT_EQ(operations.SumMovements(core::AccountId(1), std::nullopt),
            -1250 + 300);

  // Only a refund can belong to an expense.
  EXPECT_FALSE(db.Execute("UPDATE operation SET refund_of = 1 WHERE id = 5"));
  // ON DELETE CASCADE of movement.operation_id points to the new table.
  ASSERT_TRUE(operations.Delete(core::OperationId(5)));
  EXPECT_EQ(operations.SumMovements(core::AccountId(2), std::nullopt), 0);
}

// Migration 0007 (ADR-0023) rebuilds the account table: every account keeps
// its id and data and is your own; movements still refer to it.
TEST(PeopleMigrationTest, KeepsAccountsAsOwnAccounts) {
  sqlite::Database db = sqlite::Database::Open(":memory:").value();
  ASSERT_TRUE(db.Execute("PRAGMA foreign_keys = ON"));
  ASSERT_TRUE(ApplyMigrations(db, EmbeddedMigrationScripts().first(6)));
  const core::Status setup = db.Execute(R"sql(
      INSERT INTO currency (code, minor_digits) VALUES ('EUR', 2);
      INSERT INTO account (id, name, currency, archived, allow_negative)
      VALUES (1, 'Cash', 'EUR', 0, 0), (4, 'Visa', 'EUR', 1, 1);
      INSERT INTO category (id, name, kind) VALUES (1, 'Food', 'expense');
      INSERT INTO operation (id, date, type) VALUES (1, '2026-12-01', 'expense');
      INSERT INTO movement (operation_id, account_id, category_id, amount_minor)
      VALUES (1, 4, 1, -1250);
  )sql");
  ASSERT_TRUE(setup.has_value()) << setup.error().message;

  const core::Status migrated = ApplyMigrations(db, EmbeddedMigrationScripts());
  ASSERT_TRUE(migrated.has_value()) << migrated.error().message;

  SqliteAccountRepository accounts(&db);
  const core::Result<core::Account> visa = accounts.Get(core::AccountId(4));
  ASSERT_TRUE(visa.has_value()) << visa.error().message;
  EXPECT_EQ(visa->name, "Visa");
  EXPECT_TRUE(visa->archived);
  EXPECT_TRUE(visa->allow_negative);
  EXPECT_FALSE(visa->is_debt());
  EXPECT_EQ(accounts.List()->size(), 2U);
  SqliteOperationRepository operations(&db);
  EXPECT_EQ(operations.SumMovements(core::AccountId(4), std::nullopt), -1250);

  // Names are still unique; movements still need an existing account.
  EXPECT_TRUE(ForeignKeysOn(db));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO account (name, currency) VALUES ('Cash', 'EUR')"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO movement (operation_id, account_id, amount_minor) "
      "VALUES (1, 99, 5)"));
  // An account has a name or a person, never both or neither; a debt account
  // may go below zero.
  ASSERT_TRUE(db.Execute("INSERT INTO person (id, name) VALUES (1, 'Anna')"));
  EXPECT_FALSE(db.Execute("INSERT INTO account (currency) VALUES ('EUR')"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO account (name, currency, person_id, allow_negative) "
      "VALUES ('Anna', 'EUR', 1, 1)"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO account (currency, person_id) VALUES ('EUR', 1)"));
  EXPECT_TRUE(
      db.Execute("INSERT INTO account (currency, person_id, allow_negative) "
                 "VALUES ('EUR', 1, 1)"));
}

// Migration 0008 (ADR-0024) adds labels: existing operations keep their
// movements and have no labels.
TEST(LabelsMigrationTest, KeepsOperationsWithoutLabels) {
  sqlite::Database db = sqlite::Database::Open(":memory:").value();
  ASSERT_TRUE(db.Execute("PRAGMA foreign_keys = ON"));
  ASSERT_TRUE(ApplyMigrations(db, EmbeddedMigrationScripts().first(7)));
  const core::Status setup = db.Execute(R"sql(
      INSERT INTO currency (code, minor_digits) VALUES ('EUR', 2);
      INSERT INTO account (id, name, currency) VALUES (1, 'Cash', 'EUR');
      INSERT INTO category (id, name, kind) VALUES (1, 'Food', 'expense');
      INSERT INTO operation (id, date, type) VALUES (1, '2026-12-01', 'expense');
      INSERT INTO movement (operation_id, account_id, category_id, amount_minor)
      VALUES (1, 1, 1, -1250);
  )sql");
  ASSERT_TRUE(setup.has_value()) << setup.error().message;

  const core::Status migrated = ApplyMigrations(db, EmbeddedMigrationScripts());
  ASSERT_TRUE(migrated.has_value()) << migrated.error().message;

  SqliteOperationRepository operations(&db);
  const core::Result<core::Operation> expense =
      operations.Get(core::OperationId(1));
  ASSERT_TRUE(expense.has_value()) << expense.error().message;
  EXPECT_TRUE(expense->draft.labels().empty());
  EXPECT_EQ(operations.SumMovements(core::AccountId(1), std::nullopt), -1250);

  // A label name is not blank and unique; a link needs an existing operation
  // and label, and an operation has a label once.
  EXPECT_TRUE(ForeignKeysOn(db));
  EXPECT_FALSE(db.Execute("INSERT INTO label (name) VALUES (' ')"));
  ASSERT_TRUE(db.Execute("INSERT INTO label (id, name) VALUES (1, 'Rome')"));
  EXPECT_FALSE(db.Execute("INSERT INTO label (name) VALUES ('Rome')"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO operation_label (operation_id, label_id) VALUES (9, 1)"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO operation_label (operation_id, label_id) VALUES (1, 9)"));
  ASSERT_TRUE(db.Execute(
      "INSERT INTO operation_label (operation_id, label_id) VALUES (1, 1)"));
  EXPECT_FALSE(db.Execute(
      "INSERT INTO operation_label (operation_id, label_id) VALUES (1, 1)"));
}

}  // namespace
}  // namespace mymoney::storage

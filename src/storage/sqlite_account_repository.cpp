#include "storage/sqlite_account_repository.h"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/account.h"
#include "core/check.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/strong_id.h"
#include "storage/query_helpers.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"

namespace mymoney::storage {
namespace {

constexpr std::string_view kSelectAccount =
    "SELECT id, name, currency, archived, allow_negative, person_id "
    "FROM account";

// Reads a row (id, name, currency, archived, allow_negative, person_id). A
// debt account's name is NULL: "" in core::Account.
core::Result<core::Account> ReadAccount(const sqlite::Statement& row) {
  return core::CurrencyCode::Parse(row.Column<std::string>(2))
      .transform([&](core::CurrencyCode currency) {
        const auto person_id = row.Column<std::optional<std::int64_t>>(5);
        return core::Account{
            .id = core::AccountId(row.Column<std::int64_t>(0)),
            .name = row.Column<std::optional<std::string>>(1).value_or(""),
            .currency = currency,
            .archived = row.Column<bool>(3),
            .allow_negative = row.Column<bool>(4),
            .person_id = person_id.transform(
                [](std::int64_t id) { return core::PersonId(id); }),
        };
      });
}

std::string NotFoundMessage(core::AccountId id) {
  return std::format("no account with id {}", id.value());
}

// kNotFound if the UPDATE that just ran found no account `id`.
core::Status FoundAccount(const sqlite::Database& db, core::AccountId id) {
  if (db.ChangedRows() == 0) {
    return core::MakeError(core::ErrorCode::kNotFound, NotFoundMessage(id));
  }
  return {};
}

}  // namespace

SqliteAccountRepository::SqliteAccountRepository(sqlite::Database* db)
    : db_(db) {
  core::Check(db_ != nullptr, "SqliteAccountRepository needs a Database");
}

core::Result<core::Account> SqliteAccountRepository::Add(
    const core::NewAccount& account) {
  return db_
      ->Run(
          "INSERT INTO account (name, currency, allow_negative) "
          "VALUES (?1, ?2, ?3)",
          account.name, account.currency.code(), account.allow_negative)
      .transform([&] {
        return core::Account{
            .id = core::AccountId(db_->LastInsertId()),
            .name = account.name,
            .currency = account.currency,
            .archived = false,
            .allow_negative = account.allow_negative,
            .person_id = std::nullopt,
        };
      });
}

core::Result<core::Account> SqliteAccountRepository::Get(core::AccountId id) {
  return internal::QueryOne(*db_,
                            std::format("{} WHERE id = ?1", kSelectAccount),
                            NotFoundMessage(id), ReadAccount, id.value());
}

core::Result<core::Account> SqliteAccountRepository::GetByName(
    std::string_view name) {
  return internal::QueryOne(
      *db_, std::format("{} WHERE name = ?1", kSelectAccount),
      std::format("no account named '{}'", name), ReadAccount, name);
}

core::Result<std::vector<core::Account>> SqliteAccountRepository::List() {
  return internal::QueryAll<core::Account>(
      *db_,
      std::format("{} WHERE person_id IS NULL ORDER BY id", kSelectAccount),
      ReadAccount);
}

core::Result<core::Account> SqliteAccountRepository::AddDebtAccount(
    core::PersonId person_id, core::CurrencyCode currency) {
  return db_
      ->Run(
          "INSERT INTO account (person_id, currency, allow_negative) "
          "VALUES (?1, ?2, 1)",
          person_id.value(), currency.code())
      .transform([&] {
        return core::Account{
            .id = core::AccountId(db_->LastInsertId()),
            .name = "",
            .currency = currency,
            .archived = false,
            .allow_negative = true,
            .person_id = person_id,
        };
      });
}

core::Result<core::Account> SqliteAccountRepository::GetDebtAccount(
    core::PersonId person_id, core::CurrencyCode currency) {
  return internal::QueryOne(
      *db_,
      std::format("{} WHERE person_id = ?1 AND currency = ?2", kSelectAccount),
      std::format("person {} has no account in {}", person_id.value(),
                  currency.code()),
      ReadAccount, person_id.value(), currency.code());
}

core::Result<std::vector<core::Account>>
SqliteAccountRepository::ListDebtAccounts() {
  return internal::QueryAll<core::Account>(
      *db_,
      std::format("{} WHERE person_id IS NOT NULL ORDER BY id", kSelectAccount),
      ReadAccount);
}

core::Status SqliteAccountRepository::SetArchived(core::AccountId id,
                                                  bool archived) {
  return db_
      ->Run("UPDATE account SET archived = ?2 WHERE id = ?1", id.value(),
            archived)
      .and_then([&] { return FoundAccount(*db_, id); });
}

core::Status SqliteAccountRepository::SetAllowNegative(core::AccountId id,
                                                       bool allow_negative) {
  return db_
      ->Run("UPDATE account SET allow_negative = ?2 WHERE id = ?1", id.value(),
            allow_negative)
      .and_then([&] { return FoundAccount(*db_, id); });
}

core::Status SqliteAccountRepository::Rename(core::AccountId id,
                                             std::string_view name) {
  return db_
      ->Run("UPDATE account SET name = ?2 WHERE id = ?1", id.value(), name)
      .and_then([&] { return FoundAccount(*db_, id); });
}

}  // namespace mymoney::storage

#include "storage/sqlite_setting_repository.h"

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "core/check.h"
#include "core/error.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"

namespace mymoney::storage {

SqliteSettingRepository::SqliteSettingRepository(sqlite::Database* db)
    : db_(db) {
  core::Check(db_ != nullptr, "SqliteSettingRepository needs a Database");
}

core::Result<std::optional<std::string>> SqliteSettingRepository::Get(
    std::string_view key) {
  core::Check(!key.empty(), "a setting needs a key");
  core::Result<sqlite::Statement> select =
      db_->Prepare("SELECT value FROM setting WHERE key = ?1", key);
  if (!select) {
    return std::unexpected(std::move(select).error());
  }
  return select->Step().transform(
      [&](bool has_row) -> std::optional<std::string> {
        if (!has_row) {
          return std::nullopt;
        }
        return select->Column<std::string>(0);
      });
}

core::Status SqliteSettingRepository::Set(std::string_view key,
                                          std::string_view value) {
  core::Check(!key.empty(), "a setting needs a key");
  return db_->Run(
      "INSERT INTO setting (key, value) VALUES (?1, ?2) "
      "ON CONFLICT (key) DO UPDATE SET value = excluded.value",
      key, value);
}

}  // namespace mymoney::storage

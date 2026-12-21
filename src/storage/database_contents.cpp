#include "storage/database_contents.h"

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>

#include "core/error.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"

namespace mymoney::storage {
namespace {

core::Result<std::int64_t> CountRows(sqlite::Database& db,
                                     std::string_view table) {
  return db.Prepare(std::format("SELECT COUNT(*) FROM {}", table))
      .and_then([](sqlite::Statement statement) {
        return statement.Step().transform([&](bool /*has_row*/) {
          return statement.Column<std::int64_t>(0);
        });
      });
}

}  // namespace

bool DatabaseContents::IsEmpty() const { return *this == DatabaseContents{}; }

core::Result<DatabaseContents> CountContents(sqlite::Database& db) {
  DatabaseContents contents;
  const std::array<std::pair<std::string_view, std::int64_t*>, 8> tables = {
      {
          {"account", &contents.accounts},
          {"operation", &contents.operations},
          {"category", &contents.categories},
          {"person", &contents.people},
          {"label", &contents.labels},
          {"currency", &contents.currencies},
          {"exchange_rate", &contents.exchange_rates},
          {"setting", &contents.settings},
      },
  };
  for (const auto& [table, count] : tables) {
    const core::Result<std::int64_t> rows = CountRows(db, table);
    if (!rows) {
      return std::unexpected(rows.error());
    }
    *count = *rows;
  }
  return contents;
}

core::Status DeleteAllData(sqlite::Database& db) {
  // Referencing rows first, so no foreign key is ever left dangling.
  return db.Execute(
      "DELETE FROM operation_label;"
      "DELETE FROM movement;"
      "DELETE FROM operation;"
      "DELETE FROM label;"
      "DELETE FROM account;"
      "DELETE FROM person;"
      "DELETE FROM category;"
      "DELETE FROM exchange_rate;"
      "DELETE FROM setting;"
      "DELETE FROM currency;");
}

core::Status CopyDatabase(sqlite::Database& db, const std::string& path) {
  // SQLite takes UTF-8 file names; so does this check.
  if (std::filesystem::exists(
          std::filesystem::path(std::u8string(path.begin(), path.end())))) {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        std::format("cannot copy the database: '{}' exists", path));
  }
  if (db.InTransaction()) {
    return core::MakeError(
        core::ErrorCode::kStorage,
        "cannot copy the database while a transaction is open");
  }
  return db.Run("VACUUM INTO ?1", std::string_view(path));
}

}  // namespace mymoney::storage

#ifndef MYMONEY_STORAGE_DATABASE_CONTENTS_H_
#define MYMONEY_STORAGE_DATABASE_CONTENTS_H_

// What a database holds, emptying it and copying it: replacing a database
// with the old app's backup (ADR-0026 amendment).

#include <cstdint>
#include <string>

#include "core/error.h"
#include "storage/sqlite/database.h"

namespace mymoney::storage {

// How many rows of each kind the database holds.
struct DatabaseContents {
  std::int64_t accounts = 0;  // debt accounts included
  std::int64_t operations = 0;
  std::int64_t categories = 0;  // groups included
  std::int64_t people = 0;
  std::int64_t labels = 0;
  std::int64_t currencies = 0;
  std::int64_t exchange_rates = 0;
  std::int64_t settings = 0;

  [[nodiscard]] bool IsEmpty() const;

  friend bool operator==(const DatabaseContents&,
                         const DatabaseContents&) = default;
};

[[nodiscard]] core::Result<DatabaseContents> CountContents(
    sqlite::Database& db);

// Deletes every row of every table; the schema and its version stay, and
// new ids start from 1 again, as in a new file. Run it in the same
// transaction as what replaces the data.
[[nodiscard]] core::Status DeleteAllData(sqlite::Database& db);

// Writes a consistent copy of the database to a new file (SQLite's VACUUM
// INTO). Fails if the file exists or a transaction is open.
[[nodiscard]] core::Status CopyDatabase(sqlite::Database& db,
                                        const std::string& path);

}  // namespace mymoney::storage

#endif  // MYMONEY_STORAGE_DATABASE_CONTENTS_H_

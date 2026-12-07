#ifndef MYMONEY_STORAGE_SQLITE_SETTING_REPOSITORY_H_
#define MYMONEY_STORAGE_SQLITE_SETTING_REPOSITORY_H_

#include <optional>
#include <string>
#include <string_view>

#include "core/error.h"
#include "core/repositories/setting_repository.h"
#include "storage/sqlite/database.h"

namespace mymoney::storage {

class SqliteSettingRepository final : public core::SettingRepository {
 public:
  // The database is not owned and must outlive the repository.
  explicit SqliteSettingRepository(sqlite::Database* db);

  core::Result<std::optional<std::string>> Get(std::string_view key) override;
  core::Status Set(std::string_view key, std::string_view value) override;

 private:
  sqlite::Database* db_;
};

}  // namespace mymoney::storage

#endif  // MYMONEY_STORAGE_SQLITE_SETTING_REPOSITORY_H_

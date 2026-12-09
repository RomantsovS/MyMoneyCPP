#ifndef MYMONEY_STORAGE_SQLITE_PERSON_REPOSITORY_H_
#define MYMONEY_STORAGE_SQLITE_PERSON_REPOSITORY_H_

#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/person.h"
#include "core/repositories/person_repository.h"
#include "core/strong_id.h"
#include "storage/sqlite/database.h"

namespace mymoney::storage {

class SqlitePersonRepository final : public core::PersonRepository {
 public:
  // The database is not owned and must outlive the repository.
  explicit SqlitePersonRepository(sqlite::Database* db);

  core::Result<core::Person> Add(std::string_view name) override;
  core::Result<core::Person> Get(core::PersonId id) override;
  core::Result<core::Person> GetByName(std::string_view name) override;
  core::Result<std::vector<core::Person>> List() override;
  core::Status Rename(core::PersonId id, std::string_view name) override;
  // The trigger person_archived (migration 0007) archives the person's debt
  // accounts in the same statement.
  core::Status SetArchived(core::PersonId id, bool archived) override;

 private:
  sqlite::Database* db_;
};

}  // namespace mymoney::storage

#endif  // MYMONEY_STORAGE_SQLITE_PERSON_REPOSITORY_H_

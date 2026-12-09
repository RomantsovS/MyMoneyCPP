#ifndef MYMONEY_STORAGE_SQLITE_LABEL_REPOSITORY_H_
#define MYMONEY_STORAGE_SQLITE_LABEL_REPOSITORY_H_

#include <cstdint>
#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/label.h"
#include "core/repositories/label_repository.h"
#include "core/strong_id.h"
#include "storage/sqlite/database.h"

namespace mymoney::storage {

class SqliteLabelRepository final : public core::LabelRepository {
 public:
  // The database is not owned and must outlive the repository.
  explicit SqliteLabelRepository(sqlite::Database* db);

  core::Result<core::Label> Add(std::string_view name) override;
  core::Result<core::Label> Get(core::LabelId id) override;
  core::Result<core::Label> GetByName(std::string_view name) override;
  core::Result<std::vector<core::Label>> List() override;
  core::Status Rename(core::LabelId id, std::string_view name) override;
  core::Status SetArchived(core::LabelId id, bool archived) override;
  // The foreign key of operation_label (ON DELETE RESTRICT, migration 0008)
  // refuses a label that an operation has.
  core::Status Delete(core::LabelId id) override;
  core::Result<std::int64_t> CountOperations(core::LabelId id) override;

 private:
  sqlite::Database* db_;
};

}  // namespace mymoney::storage

#endif  // MYMONEY_STORAGE_SQLITE_LABEL_REPOSITORY_H_

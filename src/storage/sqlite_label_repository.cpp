#include "storage/sqlite_label_repository.h"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "core/check.h"
#include "core/error.h"
#include "core/label.h"
#include "core/strong_id.h"
#include "storage/query_helpers.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"

namespace mymoney::storage {
namespace {

constexpr std::string_view kSelectLabel =
    "SELECT id, name, archived FROM label";

// Reads a row (id, name, archived).
core::Result<core::Label> ReadLabel(const sqlite::Statement& row) {
  return core::Label{
      .id = core::LabelId(row.Column<std::int64_t>(0)),
      .name = row.Column<std::string>(1),
      .archived = row.Column<bool>(2),
  };
}

std::string NotFoundMessage(core::LabelId id) {
  return std::format("no label with id {}", id.value());
}

// kNotFound if the statement that just ran found no label `id`.
core::Status FoundLabel(const sqlite::Database& db, core::LabelId id) {
  if (db.ChangedRows() == 0) {
    return core::MakeError(core::ErrorCode::kNotFound, NotFoundMessage(id));
  }
  return {};
}

}  // namespace

SqliteLabelRepository::SqliteLabelRepository(sqlite::Database* db) : db_(db) {
  core::Check(db_ != nullptr, "SqliteLabelRepository needs a Database");
}

core::Result<core::Label> SqliteLabelRepository::Add(std::string_view name) {
  return db_->Run("INSERT INTO label (name) VALUES (?1)", name).transform([&] {
    return core::Label{
        .id = core::LabelId(db_->LastInsertId()),
        .name = std::string(name),
        .archived = false,
    };
  });
}

core::Result<core::Label> SqliteLabelRepository::Get(core::LabelId id) {
  return internal::QueryOne(*db_, std::format("{} WHERE id = ?1", kSelectLabel),
                            NotFoundMessage(id), ReadLabel, id.value());
}

core::Result<core::Label> SqliteLabelRepository::GetByName(
    std::string_view name) {
  return internal::QueryOne(
      *db_, std::format("{} WHERE name = ?1", kSelectLabel),
      std::format("no label named '{}'", name), ReadLabel, name);
}

core::Result<std::vector<core::Label>> SqliteLabelRepository::List() {
  return internal::QueryAll<core::Label>(
      *db_, std::format("{} ORDER BY name", kSelectLabel), ReadLabel);
}

core::Status SqliteLabelRepository::Rename(core::LabelId id,
                                           std::string_view name) {
  return db_->Run("UPDATE label SET name = ?2 WHERE id = ?1", id.value(), name)
      .and_then([&] { return FoundLabel(*db_, id); });
}

core::Status SqliteLabelRepository::SetArchived(core::LabelId id,
                                                bool archived) {
  return db_
      ->Run("UPDATE label SET archived = ?2 WHERE id = ?1", id.value(),
            archived)
      .and_then([&] { return FoundLabel(*db_, id); });
}

core::Status SqliteLabelRepository::Delete(core::LabelId id) {
  return db_->Run("DELETE FROM label WHERE id = ?1", id.value()).and_then([&] {
    return FoundLabel(*db_, id);
  });
}

core::Result<std::int64_t> SqliteLabelRepository::CountOperations(
    core::LabelId id) {
  return internal::QueryOne(
      *db_, "SELECT count(*) FROM operation_label WHERE label_id = ?1",
      "count(*) returned no row",
      [](const sqlite::Statement& row) -> core::Result<std::int64_t> {
        return row.Column<std::int64_t>(0);
      },
      id.value());
}

}  // namespace mymoney::storage

#include "storage/sqlite_person_repository.h"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "core/check.h"
#include "core/error.h"
#include "core/person.h"
#include "core/strong_id.h"
#include "storage/query_helpers.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"

namespace mymoney::storage {
namespace {

constexpr std::string_view kSelectPerson =
    "SELECT id, name, archived FROM person";

// Reads a row (id, name, archived).
core::Result<core::Person> ReadPerson(const sqlite::Statement& row) {
  return core::Person{
      .id = core::PersonId(row.Column<std::int64_t>(0)),
      .name = row.Column<std::string>(1),
      .archived = row.Column<bool>(2),
  };
}

std::string NotFoundMessage(core::PersonId id) {
  return std::format("no person with id {}", id.value());
}

// kNotFound if the UPDATE that just ran found no person `id`.
core::Status FoundPerson(const sqlite::Database& db, core::PersonId id) {
  if (db.ChangedRows() == 0) {
    return core::MakeError(core::ErrorCode::kNotFound, NotFoundMessage(id));
  }
  return {};
}

}  // namespace

SqlitePersonRepository::SqlitePersonRepository(sqlite::Database* db) : db_(db) {
  core::Check(db_ != nullptr, "SqlitePersonRepository needs a Database");
}

core::Result<core::Person> SqlitePersonRepository::Add(std::string_view name) {
  return db_->Run("INSERT INTO person (name) VALUES (?1)", name).transform([&] {
    return core::Person{
        .id = core::PersonId(db_->LastInsertId()),
        .name = std::string(name),
        .archived = false,
    };
  });
}

core::Result<core::Person> SqlitePersonRepository::Get(core::PersonId id) {
  return internal::QueryOne(*db_,
                            std::format("{} WHERE id = ?1", kSelectPerson),
                            NotFoundMessage(id), ReadPerson, id.value());
}

core::Result<core::Person> SqlitePersonRepository::GetByName(
    std::string_view name) {
  return internal::QueryOne(
      *db_, std::format("{} WHERE name = ?1", kSelectPerson),
      std::format("no person named '{}'", name), ReadPerson, name);
}

core::Result<std::vector<core::Person>> SqlitePersonRepository::List() {
  return internal::QueryAll<core::Person>(
      *db_, std::format("{} ORDER BY id", kSelectPerson), ReadPerson);
}

core::Status SqlitePersonRepository::Rename(core::PersonId id,
                                            std::string_view name) {
  return db_->Run("UPDATE person SET name = ?2 WHERE id = ?1", id.value(), name)
      .and_then([&] { return FoundPerson(*db_, id); });
}

core::Status SqlitePersonRepository::SetArchived(core::PersonId id,
                                                 bool archived) {
  // ChangedRows() counts the person's row only, not the trigger's updates.
  return db_
      ->Run("UPDATE person SET archived = ?2 WHERE id = ?1", id.value(),
            archived)
      .and_then([&] { return FoundPerson(*db_, id); });
}

}  // namespace mymoney::storage

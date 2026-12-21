#include "storage/sqlite/transaction.h"

#include <expected>
#include <string>
#include <string_view>
#include <utility>

#include "core/check.h"
#include "core/error.h"
#include "storage/sqlite/database.h"

namespace mymoney::storage::sqlite {

namespace {

// Every nested transaction uses one savepoint name: RELEASE and ROLLBACK TO
// act on the most recent savepoint of a name, which is the innermost open one.
// ROLLBACK TO keeps the savepoint open, so it is released afterwards.
constexpr std::string_view kBeginNested = "SAVEPOINT mymoney_nested";
constexpr std::string_view kCommitNested = "RELEASE mymoney_nested";
constexpr std::string_view kRollbackNested =
    "ROLLBACK TO mymoney_nested; RELEASE mymoney_nested";

}  // namespace

core::Result<Transaction> Transaction::Begin(Database& db) {
  const bool nested = db.InTransaction();
  // IMMEDIATE takes the write lock at once instead of at the first write; a
  // nested transaction already has it.
  if (core::Status status =
          db.Execute(std::string(nested ? kBeginNested : "BEGIN IMMEDIATE"));
      !status) {
    return std::unexpected(std::move(status).error());
  }
  return Transaction(&db, nested);
}

Transaction::Transaction(Transaction&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)), nested_(other.nested_) {}

Transaction& Transaction::operator=(Transaction&& other) noexcept {
  if (this != &other) {
    RollbackIfActive();
    db_ = std::exchange(other.db_, nullptr);
    nested_ = other.nested_;
  }
  return *this;
}

Transaction::~Transaction() { RollbackIfActive(); }

core::Status Transaction::Commit() {
  core::Check(db_ != nullptr, "Commit() on a finished transaction");
  core::Status status =
      db_->Execute(std::string(nested_ ? kCommitNested : "COMMIT"));
  if (status) {
    db_ = nullptr;  // only on success; a failed COMMIT is rolled back later
  }
  return status;
}

void Transaction::RollbackIfActive() noexcept {
  if (db_ != nullptr) {
    // Nothing useful can be done if ROLLBACK itself fails.
    static_cast<void>(
        db_->Execute(std::string(nested_ ? kRollbackNested : "ROLLBACK")));
    db_ = nullptr;
  }
}

}  // namespace mymoney::storage::sqlite

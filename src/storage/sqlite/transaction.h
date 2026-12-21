#ifndef MYMONEY_STORAGE_SQLITE_TRANSACTION_H_
#define MYMONEY_STORAGE_SQLITE_TRANSACTION_H_

#include "core/error.h"
#include "storage/sqlite/database.h"

namespace mymoney::storage::sqlite {

// A database transaction as a scope guard (ADR-0013): everything between
// Begin() and Commit() is stored together - or not at all. If the Transaction
// is destroyed without a successful Commit() (an early error return), its
// changes are rolled back.
//
// Transactions nest (ADR-0026): Begin() inside an open transaction starts a
// savepoint. Its Commit() keeps its changes for the outer transaction, which
// still decides whether they are stored; its rollback undoes only its own
// changes. So a caller can run many repository calls - each with its own
// Transaction - as one unit.
class Transaction {
 public:
  // The database is not owned and must outlive the transaction.
  [[nodiscard]] static core::Result<Transaction> Begin(Database& db);

  Transaction(const Transaction&) = delete;
  Transaction& operator=(const Transaction&) = delete;
  Transaction(Transaction&& other) noexcept;
  Transaction& operator=(Transaction&& other) noexcept;
  ~Transaction();

  [[nodiscard]] core::Status Commit();

 private:
  Transaction(Database* db, bool nested) : db_(db), nested_(nested) {}

  void RollbackIfActive() noexcept;

  Database* db_;  // nullptr once committed or moved from
  bool nested_;   // a savepoint inside an open transaction
};

}  // namespace mymoney::storage::sqlite

#endif  // MYMONEY_STORAGE_SQLITE_TRANSACTION_H_

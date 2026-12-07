#ifndef MYMONEY_CORE_REPOSITORIES_ACCOUNT_REPOSITORY_H_
#define MYMONEY_CORE_REPOSITORIES_ACCOUNT_REPOSITORY_H_

#include <string_view>
#include <vector>

#include "core/account.h"
#include "core/error.h"
#include "core/strong_id.h"

namespace mymoney::core {

// Storage of accounts. Implemented with SQLite in M2.
// Validation is the job of AccountService; a repository only stores.
class AccountRepository {
 public:
  virtual ~AccountRepository() = default;

  // Stores the account and returns it with its new id.
  [[nodiscard]] virtual Result<Account> Add(const NewAccount& account) = 0;
  // kNotFound if there is no account with this id.
  [[nodiscard]] virtual Result<Account> Get(AccountId id) = 0;
  // Account names are unique (ADR-0014). kNotFound if there is none.
  [[nodiscard]] virtual Result<Account> GetByName(std::string_view name) = 0;
  [[nodiscard]] virtual Result<std::vector<Account>> List() = 0;
  // kNotFound if there is no account with this id.
  [[nodiscard]] virtual Status SetArchived(AccountId id, bool archived) = 0;
  // kNotFound if there is no account with this id.
  [[nodiscard]] virtual Status SetAllowNegative(AccountId id,
                                                bool allow_negative) = 0;
  // kNotFound if there is no account with this id.
  [[nodiscard]] virtual Status Rename(AccountId id, std::string_view name) = 0;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_REPOSITORIES_ACCOUNT_REPOSITORY_H_

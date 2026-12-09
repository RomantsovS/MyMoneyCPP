#ifndef MYMONEY_CORE_REPOSITORIES_ACCOUNT_REPOSITORY_H_
#define MYMONEY_CORE_REPOSITORIES_ACCOUNT_REPOSITORY_H_

#include <string_view>
#include <vector>

#include "core/account.h"
#include "core/currency_code.h"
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
  // Account names are unique (ADR-0014). kNotFound if there is none. Debt
  // accounts have no name and are never found.
  [[nodiscard]] virtual Result<Account> GetByName(std::string_view name) = 0;
  // Your own accounts, ordered by id; not the debt accounts (ADR-0023).
  [[nodiscard]] virtual Result<std::vector<Account>> List() = 0;

  // A new debt account of `person_id` in `currency` (ADR-0023): no name, may
  // go below zero. A storage error if the person or the currency is unknown,
  // or the person already has an account in this currency.
  [[nodiscard]] virtual Result<Account> AddDebtAccount(
      PersonId person_id, CurrencyCode currency) = 0;
  // kNotFound if the person has no account in this currency.
  [[nodiscard]] virtual Result<Account> GetDebtAccount(
      PersonId person_id, CurrencyCode currency) = 0;
  // The debt accounts of all people, ordered by id.
  [[nodiscard]] virtual Result<std::vector<Account>> ListDebtAccounts() = 0;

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

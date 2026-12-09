#include "core/services/account_service.h"

#include <expected>
#include <string>
#include <string_view>
#include <utility>

#include "core/account.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/error.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/strong_id.h"
#include "core/validation.h"

namespace mymoney::core {

AccountService::AccountService(CurrencyRepository* currencies,
                               AccountRepository* accounts)
    : currencies_(currencies), accounts_(accounts) {
  Check(currencies_ != nullptr, "AccountService needs a CurrencyRepository");
  Check(accounts_ != nullptr, "AccountService needs an AccountRepository");
}

Result<Account> AccountService::Create(const NewAccount& account) {
  return ValidateName(account.name, "account")
      .and_then([&] {
        return CheckNameIsFree(accounts_->GetByName(account.name), "account",
                               account.name);
      })
      .and_then([&] { return currencies_->Get(account.currency); })
      .and_then(
          [&](const Currency& /*known*/) { return accounts_->Add(account); });
}

Result<Account> AccountService::GetOwnAccount(AccountId id,
                                              std::string_view refusal) {
  Result<Account> account = accounts_->Get(id);
  if (account && account->is_debt()) {
    return MakeError(ErrorCode::kRuleViolation, std::string(refusal));
  }
  return account;
}

Result<Account> AccountService::Rename(AccountId id, std::string_view name) {
  Result<Account> account =
      GetOwnAccount(id, "a person's debt account has no name of its own");
  if (!account || account->name == name) {
    return account;  // unknown id, or nothing to change
  }
  return ValidateName(name, "account")
      .and_then([&] {
        return CheckNameIsFree(accounts_->GetByName(name), "account", name);
      })
      .and_then([&] { return accounts_->Rename(id, name); })
      .transform([&] {
        account->name = std::string(name);
        return std::move(*account);
      });
}

Status AccountService::Archive(AccountId id) {
  return GetOwnAccount(id,
                       "a person's debt account is archived with the person")
      .and_then([&](const Account& /*own*/) {
        return accounts_->SetArchived(id, true);
      });
}

Status AccountService::Unarchive(AccountId id) {
  return GetOwnAccount(id,
                       "a person's debt account is archived with the person")
      .and_then([&](const Account& /*own*/) {
        return accounts_->SetArchived(id, false);
      });
}

Status AccountService::SetAllowNegative(AccountId id, bool allow_negative) {
  return GetOwnAccount(id, "a person's debt account always may go below zero")
      .and_then([&](const Account& /*own*/) {
        return accounts_->SetAllowNegative(id, allow_negative);
      });
}

}  // namespace mymoney::core

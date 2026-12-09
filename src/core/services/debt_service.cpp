#include "core/services/debt_service.h"

#include <expected>
#include <format>

#include "core/account.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/person_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

DebtService::DebtService(PersonRepository* persons, AccountRepository* accounts,
                         CurrencyRepository* currencies)
    : persons_(persons), accounts_(accounts), currencies_(currencies) {
  Check(persons_ != nullptr, "DebtService needs a PersonRepository");
  Check(accounts_ != nullptr, "DebtService needs an AccountRepository");
  Check(currencies_ != nullptr, "DebtService needs a CurrencyRepository");
}

Result<Account> DebtService::DebtAccount(PersonId person_id,
                                         CurrencyCode currency) {
  const Result<Person> person = persons_->Get(person_id);
  if (!person) {
    return std::unexpected(person.error());
  }
  if (person->archived) {
    return MakeError(ErrorCode::kRuleViolation,
                     std::format("'{}' is archived", person->name));
  }
  if (const Result<Currency> known = currencies_->Get(currency); !known) {
    return std::unexpected(known.error());
  }
  Result<Account> existing = accounts_->GetDebtAccount(person_id, currency);
  if (existing || existing.error().code != ErrorCode::kNotFound) {
    return existing;
  }
  return accounts_->AddDebtAccount(person_id, currency);
}

}  // namespace mymoney::core

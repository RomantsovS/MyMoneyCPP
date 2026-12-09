#include "core/services/person_service.h"

#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/account.h"
#include "core/check.h"
#include "core/error.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/strong_id.h"
#include "core/validation.h"

namespace mymoney::core {

PersonService::PersonService(PersonRepository* persons,
                             AccountRepository* accounts,
                             OperationRepository* operations)
    : persons_(persons), accounts_(accounts), operations_(operations) {
  Check(persons_ != nullptr, "PersonService needs a PersonRepository");
  Check(accounts_ != nullptr, "PersonService needs an AccountRepository");
  Check(operations_ != nullptr, "PersonService needs an OperationRepository");
}

Result<Person> PersonService::Create(std::string_view name) {
  return ValidateName(name, "person")
      .and_then([&] {
        return CheckNameIsFree(persons_->GetByName(name), "person", name);
      })
      .and_then([&] { return persons_->Add(name); });
}

Result<Person> PersonService::Rename(PersonId id, std::string_view name) {
  Result<Person> person = persons_->Get(id);
  if (!person || person->name == name) {
    return person;  // unknown id, or nothing to change
  }
  return ValidateName(name, "person")
      .and_then([&] {
        return CheckNameIsFree(persons_->GetByName(name), "person", name);
      })
      .and_then([&] { return persons_->Rename(id, name); })
      .transform([&] {
        person->name = std::string(name);
        return std::move(*person);
      });
}

Status PersonService::Archive(PersonId id) {
  const Result<Person> person = persons_->Get(id);
  if (!person) {
    return std::unexpected(person.error());
  }
  const Result<std::vector<Account>> debts = accounts_->ListDebtAccounts();
  if (!debts) {
    return std::unexpected(debts.error());
  }
  for (const Account& account : *debts) {
    if (account.person_id != id) {
      continue;
    }
    const Result<std::int64_t> balance =
        operations_->SumMovements(account.id, std::nullopt);
    if (!balance) {
      return std::unexpected(balance.error());
    }
    if (*balance != 0) {
      return MakeError(
          ErrorCode::kRuleViolation,
          std::format("'{}' still has a debt in {}; settle it before archiving",
                      person->name, account.currency.code()));
    }
  }
  return persons_->SetArchived(id, true);
}

Status PersonService::Unarchive(PersonId id) {
  return persons_->SetArchived(id, false);
}

}  // namespace mymoney::core

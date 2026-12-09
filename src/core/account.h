#ifndef MYMONEY_CORE_ACCOUNT_H_
#define MYMONEY_CORE_ACCOUNT_H_

#include <optional>
#include <string>

#include "core/currency_code.h"
#include "core/strong_id.h"

namespace mymoney::core {

// There is deliberately no account type (cash, card, ...): the name says what
// an account is ("Cash USD", "Card USD Bank1"). Grouping comes later with
// user-defined account tags such as "liquid".

// An account that is not stored yet - it has no id (ADR-0012).
struct NewAccount {
  std::string name;
  CurrencyCode currency;
  bool allow_negative = false;  // see Account
};

// A stored account. Every account holds money in exactly one currency.
//
// Your own account has a name. A person's debt account (ADR-0023) has a
// `person_id` instead and no name ("" here; the frontends show "Anna · EUR");
// its balance is positive when the person owes you. There is one per person
// and currency, it always may go below zero, and it is archived together with
// its person.
struct Account {
  AccountId id;
  std::string name;
  CurrencyCode currency;
  bool archived = false;  // archived accounts get no new operations
  // A credit card or a loan: going below zero is normal, so saving an
  // operation never warns about it (ADR-0021).
  bool allow_negative = false;
  std::optional<PersonId> person_id = std::nullopt;  // a debt account only

  [[nodiscard]] bool is_debt() const { return person_id.has_value(); }

  friend bool operator==(const Account&, const Account&) = default;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_ACCOUNT_H_

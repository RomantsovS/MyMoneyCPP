#ifndef MYMONEY_CORE_PERSON_H_
#define MYMONEY_CORE_PERSON_H_

#include <string>

#include "core/strong_id.h"

namespace mymoney::core {

// Someone you lend money to, borrow from or share expenses with (ADR-0023).
// What they owe, or you owe them, is kept in their debt accounts, one per
// currency (Account::person_id).
struct Person {
  PersonId id;
  std::string name;  // unique, like account names
  // An archived person gets no new operations; their debt accounts are
  // archived with them. Only a person whose debts are all zero is archived.
  bool archived = false;

  friend bool operator==(const Person&, const Person&) = default;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_PERSON_H_

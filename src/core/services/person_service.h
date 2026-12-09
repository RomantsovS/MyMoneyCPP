#ifndef MYMONEY_CORE_SERVICES_PERSON_SERVICE_H_
#define MYMONEY_CORE_SERVICES_PERSON_SERVICE_H_

#include <string_view>

#include "core/error.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

// Creates, renames and archives people, enforcing the rules (ADR-0023).
class PersonService {
 public:
  // The repositories are not owned and must outlive the service.
  PersonService(PersonRepository* persons, AccountRepository* accounts,
                OperationRepository* operations);

  // The name must not be blank and not used by another person.
  [[nodiscard]] Result<Person> Create(std::string_view name);
  // A new name follows the rules of Create(); keeping the old name is fine.
  [[nodiscard]] Result<Person> Rename(PersonId id, std::string_view name);
  // Archives the person and their debt accounts. kRuleViolation unless all
  // their debts are zero: an archived person's debts would be hidden.
  [[nodiscard]] Status Archive(PersonId id);
  // Makes an archived person and their debt accounts usable again.
  [[nodiscard]] Status Unarchive(PersonId id);

 private:
  PersonRepository* persons_;
  AccountRepository* accounts_;
  OperationRepository* operations_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_PERSON_SERVICE_H_

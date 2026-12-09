#ifndef MYMONEY_CORE_SERVICES_DEBT_SERVICE_H_
#define MYMONEY_CORE_SERVICES_DEBT_SERVICE_H_

#include "core/account.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/person_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

// The debt accounts of people (ADR-0023): one per person and currency,
// created when they are first needed.
class DebtService {
 public:
  // The repositories are not owned and must outlive the service.
  DebtService(PersonRepository* persons, AccountRepository* accounts,
              CurrencyRepository* currencies);

  // The person's debt account in `currency`, created if there is none yet.
  // kNotFound for an unknown person or currency; kRuleViolation for an
  // archived person, who gets no new operations.
  [[nodiscard]] Result<Account> DebtAccount(PersonId person_id,
                                            CurrencyCode currency);

 private:
  PersonRepository* persons_;
  AccountRepository* accounts_;
  CurrencyRepository* currencies_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_DEBT_SERVICE_H_

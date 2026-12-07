#ifndef MYMONEY_CORE_SERVICES_RATE_SERVICE_H_
#define MYMONEY_CORE_SERVICES_RATE_SERVICE_H_

#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"

namespace mymoney::core {

// What the user changes about rates by hand (ADR-0020): manual rates and each
// currency's rate source. Downloads go through RateUpdateService.
class RateService {
 public:
  // The repositories are not owned and must outlive the service.
  RateService(CurrencyRepository* currencies, ExchangeRateRepository* rates);

  // Stores a rate entered by hand (its origin becomes manual), replacing the
  // currency's rate of that day. kNotFound for an unknown currency;
  // kRuleViolation for the root currency (EUR has no rate) or if the quote
  // currency's chain leads back to the currency (a cycle).
  [[nodiscard]] Result<ExchangeRate> SetManualRate(ExchangeRate::Fields fields);

  // kNotFound for an unknown currency; kRuleViolation for the root currency,
  // or if the feed's quote currency already leads back to it (a cycle).
  [[nodiscard]] Status SetRateSource(CurrencyCode code, RateSource source);

 private:
  CurrencyRepository* currencies_;
  ExchangeRateRepository* rates_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_RATE_SERVICE_H_

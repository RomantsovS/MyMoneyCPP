#ifndef MYMONEY_CORE_SERVICES_CONVERSION_SERVICE_H_
#define MYMONEY_CORE_SERVICES_CONVERSION_SERVICE_H_

#include <chrono>
#include <span>
#include <vector>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/money.h"
#include "core/rate_ratio.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"

namespace mymoney::core {

// Amounts in several currencies, converted into one and summed (ADR-0020).
struct ConvertedSum {
  Money total;
  // The amounts that could not be converted (no rate), unchanged. They are
  // never counted as 0: the total is incomplete without them.
  std::vector<Money> unconverted;

  friend bool operator==(const ConvertedSum&, const ConvertedSum&) = default;
};

// Converts money between currencies with exact integer arithmetic (ADR-0020).
//
// Each currency's chain of rates is followed upwards (KZT -> RUB -> EUR); the
// conversion goes up from the source to the first currency both chains share,
// then down to the target. Each step uses the currency's latest rate on or
// before the date, whatever its origin, and keeps 6 extra digits; the result
// is rounded once, half away from zero, to the target's minor units.
class ConversionService {
 public:
  // The repositories are not owned and must outlive the service.
  ConversionService(CurrencyRepository* currencies,
                    ExchangeRateRepository* rates);

  // `amount` in `target` with the rates in force on `on`.
  // kNotFound: no chain of rates connects the two currencies on that date
  // ("no rate"), or a currency is unknown. kRuleViolation: the result is too
  // large for an amount, or the stored rates form a cycle.
  [[nodiscard]] Result<Money> Convert(Money amount, CurrencyCode target,
                                      std::chrono::year_month_day on);

  // The market rate on `on` (ADR-0021): 1 unit of `from` = the result in
  // units of `to`, along the same chains as Convert(), with 10 decimals in
  // the direction in which the rate is at least 1 (a rate below 1 comes as
  // 10^10 / x). kNotFound: no chain of rates connects the currencies on that
  // date. kRuleViolation: the rate is out of range, or the rates form a cycle.
  [[nodiscard]] Result<RateRatio> MarketRate(CurrencyCode from, CurrencyCode to,
                                             std::chrono::year_month_day on);

  // Converts every amount and sums the results. An amount without a rate goes
  // to `unconverted`; any other error fails the whole sum.
  [[nodiscard]] Result<ConvertedSum> ConvertSum(std::span<const Money> amounts,
                                                CurrencyCode target,
                                                std::chrono::year_month_day on);

 private:
  // The rates from `currency` upwards: its rate, its quote's rate, and so on,
  // until a currency without a rate on that date.
  Result<std::vector<ExchangeRate>> Chain(CurrencyCode currency,
                                          std::chrono::year_month_day on);

  CurrencyRepository* currencies_;
  ExchangeRateRepository* rates_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_CONVERSION_SERVICE_H_

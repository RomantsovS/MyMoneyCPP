#ifndef MYMONEY_CORE_REPOSITORIES_EXCHANGE_RATE_REPOSITORY_H_
#define MYMONEY_CORE_REPOSITORIES_EXCHANGE_RATE_REPOSITORY_H_

#include <chrono>
#include <optional>
#include <vector>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"

namespace mymoney::core {

// Storage of exchange rates: at most one rate per currency and day (ADR-0020).
// Implemented with SQLite in M7a.
class ExchangeRateRepository {
 public:
  virtual ~ExchangeRateRepository() = default;

  // Stores the rate of rate.currency() on rate.date(), replacing a rate that
  // currency already has on that day. Both currencies must be known
  // (kStorage otherwise, like the database's foreign keys). Which rates may
  // replace which (a download never replaces a manual rate) is decided by the
  // services.
  [[nodiscard]] virtual Status Put(const ExchangeRate& rate) = 0;

  // The rate of `currency` with the latest date on or before `on`, or nullopt
  // if it has none that early.
  [[nodiscard]] virtual Result<std::optional<ExchangeRate>> GetLatest(
      CurrencyCode currency, std::chrono::year_month_day on) = 0;

  // Every rate of `currency`, the newest first.
  [[nodiscard]] virtual Result<std::vector<ExchangeRate>> List(
      CurrencyCode currency) = 0;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_REPOSITORIES_EXCHANGE_RATE_REPOSITORY_H_

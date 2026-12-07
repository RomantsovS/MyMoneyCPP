#ifndef MYMONEY_CORE_SERVICES_RATE_CHAIN_H_
#define MYMONEY_CORE_SERVICES_RATE_CHAIN_H_

#include <chrono>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/repositories/exchange_rate_repository.h"

namespace mymoney::core {

// Whether following quote currencies from `from` on day `on` - `from`, its
// latest rate's quote, that one's, ... - reaches `target` (ADR-0020). A rate
// of `target` quoted in `from` would then close a cycle. An existing cycle
// that does not pass `target` ends the walk with false.
[[nodiscard]] Result<bool> ChainReaches(ExchangeRateRepository& rates,
                                        CurrencyCode from, CurrencyCode target,
                                        std::chrono::year_month_day on);

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_RATE_CHAIN_H_

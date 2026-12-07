#include "core/services/rate_chain.h"

#include <chrono>
#include <expected>
#include <optional>
#include <set>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/repositories/exchange_rate_repository.h"

namespace mymoney::core {

Result<bool> ChainReaches(ExchangeRateRepository& rates, CurrencyCode from,
                          CurrencyCode target, std::chrono::year_month_day on) {
  std::set<CurrencyCode> seen;
  CurrencyCode current = from;
  while (current != target) {
    if (!seen.insert(current).second) {
      return false;  // an old cycle elsewhere; conversion reports it
    }
    const Result<std::optional<ExchangeRate>> next =
        rates.GetLatest(current, on);
    if (!next) {
      return std::unexpected(next.error());
    }
    if (!next->has_value()) {
      return false;
    }
    current = (*next)->quote();
  }
  return true;
}

}  // namespace mymoney::core

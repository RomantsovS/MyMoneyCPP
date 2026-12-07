#include "core/exchange_rate.h"

#include <format>
#include <string_view>

#include "core/error.h"

namespace mymoney::core {

Result<ExchangeRate> ExchangeRate::Create(const Fields& fields) {
  const auto invalid = [&](std::string_view reason) {
    return MakeError(
        ErrorCode::kInvalidArgument,
        std::format("exchange rate of {}: {}", fields.currency.code(), reason));
  };
  if (fields.currency == fields.quote) {
    return invalid("a currency cannot be quoted against itself");
  }
  if (!fields.date.ok()) {
    return invalid("the date is not a valid date");
  }
  if (fields.units <= 0) {
    return invalid("units must be positive");
  }
  if (fields.value <= 0) {
    return invalid("the rate must be positive");
  }
  return ExchangeRate(fields);
}

}  // namespace mymoney::core

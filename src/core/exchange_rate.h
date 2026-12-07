#ifndef MYMONEY_CORE_EXCHANGE_RATE_H_
#define MYMONEY_CORE_EXCHANGE_RATE_H_

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"

namespace mymoney::core {

// Where a stored rate came from (ADR-0020).
enum class RateOrigin : std::uint8_t {
  kEcb,     // the European Central Bank's daily feed
  kCbr,     // the Central Bank of Russia's daily feed
  kManual,  // entered by the user
};

// Which side of a published rate is the "units" side.
enum class RateBase : std::uint8_t {
  kCurrency,  // `units` currency = value quote: "100 KZT = 18.2363 RUB"
  kQuote,     // `units` quote = value currency: "1 EUR = 1.0801 USD"
};

// The rate of one currency against its quote currency on one day, stored
// exactly as published (ADR-0020): "units of the base side = value / 10^8 of
// the other side". Following a currency's quote currency, then that one's,
// and so on, forms the chain that conversion walks.
class ExchangeRate {
 public:
  // Values are integers scaled by 10^8: 1.0801 is stored as 108'010'000.
  static constexpr std::int64_t kValueScale = 100'000'000;

  struct Fields {
    CurrencyCode currency;
    CurrencyCode quote;
    std::chrono::year_month_day date;
    RateBase base = RateBase::kCurrency;
    std::int64_t units = 1;
    std::int64_t value = 0;  // scaled by kValueScale
    RateOrigin origin = RateOrigin::kManual;

    friend bool operator==(const Fields&, const Fields&) = default;
  };

  // kInvalidArgument if the currency is quoted against itself, the date is
  // not a real date, or units or value is not positive.
  [[nodiscard]] static Result<ExchangeRate> Create(const Fields& fields);

  [[nodiscard]] CurrencyCode currency() const { return fields_.currency; }
  [[nodiscard]] CurrencyCode quote() const { return fields_.quote; }
  [[nodiscard]] std::chrono::year_month_day date() const {
    return fields_.date;
  }
  [[nodiscard]] RateBase base() const { return fields_.base; }
  [[nodiscard]] std::int64_t units() const { return fields_.units; }
  [[nodiscard]] std::int64_t value() const { return fields_.value; }
  [[nodiscard]] RateOrigin origin() const { return fields_.origin; }

  [[nodiscard]] const Fields& fields() const { return fields_; }

  friend bool operator==(const ExchangeRate&, const ExchangeRate&) = default;

 private:
  explicit ExchangeRate(const Fields& fields) : fields_(fields) {}

  Fields fields_;
};

// "1.0801" (with `decimal_separator` '.' or ',') as a value scaled by 10^8:
// 108'010'000. At most 10 whole digits and 8 decimals, digits only - exact,
// never rounded; nullopt otherwise. Zero is accepted here; a rate refuses it.
[[nodiscard]] std::optional<std::int64_t> ParseRateValue(
    std::string_view text, char decimal_separator);

// A value scaled by 10^8 as text without trailing zeros: "1.0801", "90".
[[nodiscard]] std::string FormatRateValue(std::int64_t value);

// The rate as published: "1 EUR = 1.0801 USD", "100 KZT = 18.2363 RUB".
[[nodiscard]] std::string DescribeRate(const ExchangeRate& rate);

// A currency's latest rate counts as old when it is more than this before
// today; the Currencies page and `rate list` mark it (ADR-0020).
inline constexpr std::chrono::days kRateOldAfter{7};

// Whether the latest rate of a currency with `source`, dated `rate_date`, is
// old on `today`. Never for Off: such a currency expects no new rates.
[[nodiscard]] bool IsRateOld(std::chrono::year_month_day rate_date,
                             RateSource source,
                             std::chrono::year_month_day today);

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_EXCHANGE_RATE_H_

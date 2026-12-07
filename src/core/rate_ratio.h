#ifndef MYMONEY_CORE_RATE_RATIO_H_
#define MYMONEY_CORE_RATE_RATIO_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace mymoney::core {

// An exchange rate as an exact fraction (ADR-0021): 1 unit of one currency =
// numerator / denominator units of another. Both are positive. Used where a
// rate is worked with rather than stored: one step of a conversion chain, the
// market rate between two currencies, the rate of a transfer.
struct RateRatio {
  std::int64_t numerator;
  std::int64_t denominator;

  // The same numerator and denominator: 1/2 and 2/4 are not equal.
  friend bool operator==(const RateRatio&, const RateRatio&) = default;
};

// The rate the other way round.
[[nodiscard]] constexpr RateRatio Inverse(RateRatio rate) {
  return {.numerator = rate.denominator, .denominator = rate.numerator};
}

[[nodiscard]] constexpr bool IsAtLeastOne(RateRatio rate) {
  return rate.numerator >= rate.denominator;
}

// A rate as typed: "90.2736" or "90,2736", read like a stored rate value
// (ParseRateValue: at most 10 whole digits and 8 decimals). nullopt for zero
// or anything else.
[[nodiscard]] std::optional<RateRatio> ParseRateRatio(std::string_view text);

// The rate rounded half away from zero to `significant_digits` digits, but
// never to more than 8 decimals (what a typed rate can have) nor to less than
// whole units: 90.27364 -> 9027360 / 10^5 with 6 digits. The denominator is a
// power of ten. nullopt if the rate rounds to 0.
// Precondition: significant_digits > 0.
[[nodiscard]] std::optional<RateRatio> RoundToSignificantDigits(
    RateRatio rate, int significant_digits);

// The rate as text, rounded as above, without trailing zeros: "90.2736",
// "0.0110774", "174". "0" if it rounds to 0.
[[nodiscard]] std::string FormatRateRatio(RateRatio rate,
                                          int significant_digits);

// `amount` (minor units of a currency with `from_digits` decimals) times
// `rate`, in minor units of a currency with `to_digits` decimals, rounded half
// away from zero. nullopt if a step does not fit into int64.
// Precondition: both digit counts are in 0..18.
[[nodiscard]] std::optional<std::int64_t> ApplyRate(std::int64_t amount,
                                                    RateRatio rate,
                                                    int from_digits,
                                                    int to_digits);

// The rate that turns `from_amount` into `to_amount` (both positive, in minor
// units of currencies with `from_digits` and `to_digits` decimals): 100.00
// USD and 9027.36 RUB give 1 USD = 90.2736 RUB. nullopt if it does not fit.
// Precondition: both digit counts are in 0..18.
[[nodiscard]] std::optional<RateRatio> RateBetween(std::int64_t from_amount,
                                                   int from_digits,
                                                   std::int64_t to_amount,
                                                   int to_digits);

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_RATE_RATIO_H_

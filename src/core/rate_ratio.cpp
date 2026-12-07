#include "core/rate_ratio.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

#include "core/check.h"
#include "core/exact_math.h"
#include "core/exchange_rate.h"

namespace mymoney::core {
namespace {

constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
// A typed rate has at most 8 decimals (ParseRateValue).
constexpr int kMaxDecimals = 8;

// a * b for non-negative operands, or nullopt if it does not fit into int64.
std::optional<std::int64_t> MultiplyChecked(std::int64_t a, std::int64_t b) {
  if (b != 0 && a > kMax / b) {
    return std::nullopt;
  }
  return a * b;
}

// Precondition: 0 <= exponent <= 18.
std::int64_t PowerOfTen(int exponent) {
  Check(exponent >= 0 && exponent <= 18, "PowerOfTen needs 0..18");
  std::int64_t result = 1;
  for (int i = 0; i < exponent; ++i) {
    result *= 10;
  }
  return result;
}

int DigitCount(std::int64_t value) {
  int count = 1;
  while (value >= 10) {
    value /= 10;
    ++count;
  }
  return count;
}

// The number of decimals that gives `significant_digits` digits: the
// position of the first non-zero digit, counted from the decimal point.
int DecimalsFor(RateRatio rate, int significant_digits) {
  if (IsAtLeastOne(rate)) {
    const int whole_digits = DigitCount(rate.numerator / rate.denominator);
    return std::max(significant_digits - whole_digits, 0);
  }
  // 0.0110774: the first non-zero digit is the 2nd decimal.
  int first = 1;
  std::int64_t scaled = rate.numerator;
  while (scaled <= kMax / 10 && scaled * 10 < rate.denominator) {
    scaled *= 10;
    ++first;
  }
  return first - 1 + significant_digits;
}

}  // namespace

std::optional<RateRatio> ParseRateRatio(std::string_view text) {
  const char separator = text.contains(',') ? ',' : '.';
  const std::optional<std::int64_t> value = ParseRateValue(text, separator);
  if (!value.has_value() || *value == 0) {
    return std::nullopt;
  }
  return RateRatio{
      .numerator = *value,
      .denominator = ExchangeRate::kValueScale,
  };
}

std::optional<RateRatio> RoundToSignificantDigits(RateRatio rate,
                                                  int significant_digits) {
  Check(significant_digits > 0, "RoundToSignificantDigits needs digits > 0");
  const int decimals =
      std::min(DecimalsFor(rate, significant_digits), kMaxDecimals);
  const std::int64_t scale = PowerOfTen(decimals);
  const std::optional<std::int64_t> rounded =
      MultiplyDivideRounded(rate.numerator, scale, rate.denominator);
  if (!rounded.has_value() || *rounded == 0) {
    return std::nullopt;
  }
  return RateRatio{.numerator = *rounded, .denominator = scale};
}

std::string FormatRateRatio(RateRatio rate, int significant_digits) {
  const std::optional<RateRatio> rounded =
      RoundToSignificantDigits(rate, significant_digits);
  if (!rounded.has_value()) {
    return "0";
  }
  const std::int64_t whole = rounded->numerator / rounded->denominator;
  std::string fraction = std::format(
      "{}", rounded->denominator + (rounded->numerator % rounded->denominator));
  fraction.erase(0, 1);  // the leading 1 of the denominator
  while (fraction.ends_with('0')) {
    fraction.pop_back();
  }
  return fraction.empty() ? std::format("{}", whole)
                          : std::format("{}.{}", whole, fraction);
}

std::optional<std::int64_t> ApplyRate(std::int64_t amount, RateRatio rate,
                                      int from_digits, int to_digits) {
  std::optional<std::int64_t> numerator = rate.numerator;
  std::optional<std::int64_t> denominator = rate.denominator;
  if (to_digits > from_digits) {
    numerator =
        MultiplyChecked(*numerator, PowerOfTen(to_digits - from_digits));
  } else {
    denominator =
        MultiplyChecked(*denominator, PowerOfTen(from_digits - to_digits));
  }
  if (!numerator.has_value() || !denominator.has_value()) {
    return std::nullopt;
  }
  return MultiplyDivideRounded(amount, *numerator, *denominator);
}

std::optional<RateRatio> RateBetween(std::int64_t from_amount, int from_digits,
                                     std::int64_t to_amount, int to_digits) {
  Check(from_amount > 0 && to_amount > 0, "RateBetween needs positive amounts");
  // to_amount / 10^to_digits divided by from_amount / 10^from_digits.
  std::optional<std::int64_t> numerator = to_amount;
  std::optional<std::int64_t> denominator = from_amount;
  if (from_digits > to_digits) {
    numerator =
        MultiplyChecked(*numerator, PowerOfTen(from_digits - to_digits));
  } else {
    denominator =
        MultiplyChecked(*denominator, PowerOfTen(to_digits - from_digits));
  }
  if (!numerator.has_value() || !denominator.has_value()) {
    return std::nullopt;
  }
  return RateRatio{.numerator = *numerator, .denominator = *denominator};
}

}  // namespace mymoney::core

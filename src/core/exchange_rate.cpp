#include "core/exchange_rate.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "core/currency.h"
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

namespace {

bool AllDigits(std::string_view text) {
  return std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

std::optional<std::int64_t> ParseRateValue(std::string_view text,
                                           char decimal_separator) {
  // 10 whole digits and 8 decimals always fit into int64.
  constexpr std::size_t kMaxWholeDigits = 10;
  constexpr std::size_t kDecimals = 8;
  const std::size_t split = text.find(decimal_separator);
  const std::string_view whole = text.substr(0, split);
  const std::string_view fraction = split == std::string_view::npos
                                        ? std::string_view()
                                        : text.substr(split + 1);
  if (whole.empty() || whole.size() > kMaxWholeDigits || !AllDigits(whole) ||
      fraction.size() > kDecimals || !AllDigits(fraction) ||
      (split != std::string_view::npos && fraction.empty())) {
    return std::nullopt;
  }
  std::int64_t value = 0;
  for (const char digit : whole) {
    value = (value * 10) + (digit - '0');
  }
  for (std::size_t i = 0; i < kDecimals; ++i) {
    value = (value * 10) + (i < fraction.size() ? fraction.at(i) - '0' : 0);
  }
  return value;
}

std::string FormatRateValue(std::int64_t value) {
  std::string text = std::format("{}.{:08}", value / ExchangeRate::kValueScale,
                                 value % ExchangeRate::kValueScale);
  while (text.ends_with('0')) {
    text.pop_back();
  }
  if (text.ends_with('.')) {
    text.pop_back();
  }
  return text;
}

std::string DescribeRate(const ExchangeRate& rate) {
  const bool currency_first = rate.base() == RateBase::kCurrency;
  return std::format("{} {} = {} {}", rate.units(),
                     (currency_first ? rate.currency() : rate.quote()).code(),
                     FormatRateValue(rate.value()),
                     (currency_first ? rate.quote() : rate.currency()).code());
}

bool IsRateOld(std::chrono::year_month_day rate_date, RateSource source,
               std::chrono::year_month_day today) {
  return source != RateSource::kOff &&
         std::chrono::sys_days(today) - std::chrono::sys_days(rate_date) >
             kRateOldAfter;
}

}  // namespace mymoney::core

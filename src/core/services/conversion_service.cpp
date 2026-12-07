#include "core/services/conversion_service.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/exact_math.h"
#include "core/exchange_rate.h"
#include "core/money.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"

namespace mymoney::core {
namespace {

// Each step keeps 6 digits more than the currency's minor units (ADR-0020).
constexpr std::int64_t kExtraScale = 1'000'000;

// A conversion factor numerator / denominator; both are positive.
struct Factor {
  std::int64_t numerator;
  std::int64_t denominator;
};

// a * b for non-negative operands, or nullopt if it does not fit into int64.
std::optional<std::int64_t> MultiplyChecked(std::int64_t a, std::int64_t b) {
  if (b != 0 && a > std::numeric_limits<std::int64_t>::max() / b) {
    return std::nullopt;
  }
  return a * b;
}

std::int64_t PowerOfTen(int exponent) {
  std::int64_t result = 1;
  for (int i = 0; i < exponent; ++i) {
    result *= 10;
  }
  return result;
}

// The factor that turns an amount of rate.currency() into rate.quote(), in
// whole units: "100 KZT = 18.2363 RUB" gives 18.2363 / 100.
std::optional<Factor> CurrencyToQuote(const ExchangeRate& rate) {
  const std::optional<std::int64_t> scaled_units =
      MultiplyChecked(rate.units(), ExchangeRate::kValueScale);
  if (!scaled_units.has_value()) {
    return std::nullopt;
  }
  if (rate.base() == RateBase::kCurrency) {
    return Factor{.numerator = rate.value(), .denominator = *scaled_units};
  }
  return Factor{.numerator = *scaled_units, .denominator = rate.value()};
}

std::optional<Factor> Inverse(std::optional<Factor> factor) {
  if (!factor.has_value()) {
    return std::nullopt;
  }
  return Factor{
      .numerator = factor->denominator,
      .denominator = factor->numerator,
  };
}

// One step of a chain: `amount` (minor units of a currency with `from_digits`
// decimals, times kExtraScale) multiplied by `factor`, in minor units of a
// currency with `to_digits` decimals, times kExtraScale.
std::optional<std::int64_t> ApplyStep(std::int64_t amount,
                                      std::optional<Factor> factor,
                                      int from_digits, int to_digits) {
  if (!factor.has_value()) {
    return std::nullopt;
  }
  std::optional<std::int64_t> numerator = factor->numerator;
  std::optional<std::int64_t> denominator = factor->denominator;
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

// The currencies of a chain: the start, then each rate's quote currency.
std::vector<CurrencyCode> Nodes(CurrencyCode start,
                                const std::vector<ExchangeRate>& chain) {
  std::vector<CurrencyCode> nodes{start};
  for (const ExchangeRate& rate : chain) {
    nodes.push_back(rate.quote());
  }
  return nodes;
}

}  // namespace

ConversionService::ConversionService(CurrencyRepository* currencies,
                                     ExchangeRateRepository* rates)
    : currencies_(currencies), rates_(rates) {
  Check(currencies_ != nullptr, "ConversionService needs a CurrencyRepository");
  Check(rates_ != nullptr, "ConversionService needs an ExchangeRateRepository");
}

Result<std::vector<ExchangeRate>> ConversionService::Chain(
    CurrencyCode currency, std::chrono::year_month_day on) {
  std::vector<ExchangeRate> chain;
  std::set<CurrencyCode> seen{currency};
  CurrencyCode current = currency;
  while (true) {
    Result<std::optional<ExchangeRate>> rate = rates_->GetLatest(current, on);
    if (!rate.has_value()) {
      return std::unexpected(rate.error());
    }
    if (!rate->has_value()) {
      return chain;
    }
    chain.push_back(**rate);
    current = (*rate)->quote();
    // The services refuse rates that would form a cycle; this guards against
    // broken data, which would otherwise loop forever.
    if (!seen.insert(current).second) {
      return MakeError(
          ErrorCode::kRuleViolation,
          std::format("the exchange rates of {} form a cycle through {} on {}",
                      currency.code(), current.code(), FormatDate(on)));
    }
  }
}

Result<Money> ConversionService::Convert(Money amount, CurrencyCode target,
                                         std::chrono::year_month_day on) {
  const CurrencyCode source = amount.currency();
  if (source == target) {
    return amount;
  }
  const Result<std::vector<ExchangeRate>> up = Chain(source, on);
  if (!up.has_value()) {
    return std::unexpected(up.error());
  }
  const Result<std::vector<ExchangeRate>> down = Chain(target, on);
  if (!down.has_value()) {
    return std::unexpected(down.error());
  }

  // The first currency on the source's chain that is also on the target's.
  const std::vector<CurrencyCode> up_nodes = Nodes(source, *up);
  const std::vector<CurrencyCode> down_nodes = Nodes(target, *down);
  // up_steps rates lead from the source up to it, down_steps from the target.
  std::size_t up_steps = 0;
  std::optional<std::size_t> down_steps;
  for (; up_steps < up_nodes.size(); ++up_steps) {
    const auto it = std::ranges::find(down_nodes, up_nodes.at(up_steps));
    if (it != down_nodes.end()) {
      down_steps = static_cast<std::size_t>(it - down_nodes.begin());
      break;
    }
  }
  if (!down_steps.has_value()) {
    return MakeError(ErrorCode::kNotFound,
                     std::format("no exchange rate from {} to {} on {}",
                                 source.code(), target.code(), FormatDate(on)));
  }

  // The minor digits of a currency on the way.
  const auto digits = [&](CurrencyCode code) -> Result<int> {
    return currencies_->Get(code).transform(
        [](const Currency& currency) { return currency.minor_digits(); });
  };
  const auto too_large = [&] {
    return MakeError(
        ErrorCode::kRuleViolation,
        std::format("the amount is too large to convert from {} to {}",
                    source.code(), target.code()));
  };

  std::optional<std::int64_t> scaled =
      MultiplyDivideRounded(amount.minor_units(), kExtraScale, 1);
  for (std::size_t i = 0; i < up_steps && scaled.has_value(); ++i) {
    const Result<int> from = digits(up_nodes.at(i));
    const Result<int> to = digits(up_nodes.at(i + 1));
    if (!from.has_value() || !to.has_value()) {
      return std::unexpected(from.has_value() ? to.error() : from.error());
    }
    scaled = ApplyStep(*scaled, CurrencyToQuote(up->at(i)), *from, *to);
  }
  for (std::size_t i = *down_steps; i > 0 && scaled.has_value(); --i) {
    const Result<int> from = digits(down_nodes.at(i));
    const Result<int> to = digits(down_nodes.at(i - 1));
    if (!from.has_value() || !to.has_value()) {
      return std::unexpected(from.has_value() ? to.error() : from.error());
    }
    scaled = ApplyStep(*scaled, Inverse(CurrencyToQuote(down->at(i - 1))),
                       *from, *to);
  }
  if (!scaled.has_value()) {
    return too_large();
  }
  const std::optional<std::int64_t> minor_units =
      MultiplyDivideRounded(*scaled, 1, kExtraScale);
  if (!minor_units.has_value()) {
    return too_large();
  }
  return Money(*minor_units, target);
}

Result<ConvertedSum> ConversionService::ConvertSum(
    std::span<const Money> amounts, CurrencyCode target,
    std::chrono::year_month_day on) {
  std::int64_t total = 0;
  std::vector<Money> unconverted;
  for (const Money& amount : amounts) {
    const Result<Money> converted = Convert(amount, target, on);
    if (!converted.has_value()) {
      if (converted.error().code != ErrorCode::kNotFound) {
        return std::unexpected(converted.error());
      }
      unconverted.push_back(amount);
      continue;
    }
    const std::int64_t value = converted->minor_units();
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
    if (value > 0 ? total > kMax - value : total < kMin - value) {
      return MakeError(
          ErrorCode::kRuleViolation,
          std::format("the total in {} is too large", target.code()));
    }
    total += value;
  }
  return ConvertedSum{
      .total = Money(total, target),
      .unconverted = std::move(unconverted),
  };
}

}  // namespace mymoney::core

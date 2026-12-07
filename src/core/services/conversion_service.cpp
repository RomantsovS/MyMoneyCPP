#include "core/services/conversion_service.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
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
#include "core/rate_ratio.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"

namespace mymoney::core {
namespace {

// Each step keeps 6 digits more than the currency's minor units (ADR-0020).
constexpr std::int64_t kExtraScale = 1'000'000;
// The market rate keeps 10 decimals (ADR-0021).
constexpr std::int64_t kMarketRateScale = 10'000'000'000;

// a * b for non-negative operands, or nullopt if it does not fit into int64.
std::optional<std::int64_t> MultiplyChecked(std::int64_t a, std::int64_t b) {
  if (b != 0 && a > std::numeric_limits<std::int64_t>::max() / b) {
    return std::nullopt;
  }
  return a * b;
}

// The rate that turns an amount of rate.currency() into rate.quote(), in
// whole units: "100 KZT = 18.2363 RUB" gives 18.2363 / 100.
std::optional<RateRatio> CurrencyToQuote(const ExchangeRate& rate) {
  const std::optional<std::int64_t> scaled_units =
      MultiplyChecked(rate.units(), ExchangeRate::kValueScale);
  if (!scaled_units.has_value()) {
    return std::nullopt;
  }
  if (rate.base() == RateBase::kCurrency) {
    return RateRatio{.numerator = rate.value(), .denominator = *scaled_units};
  }
  return RateRatio{.numerator = *scaled_units, .denominator = rate.value()};
}

// One step of a conversion: from currency `from` to `to` with `rate`
// (nullopt if the stored rate is too large to use).
struct Step {
  std::optional<RateRatio> rate;
  CurrencyCode from;
  CurrencyCode to;
};

// The currencies of a chain: the start, then each rate's quote currency.
std::vector<CurrencyCode> Nodes(CurrencyCode start,
                                const std::vector<ExchangeRate>& chain) {
  std::vector<CurrencyCode> nodes{start};
  for (const ExchangeRate& rate : chain) {
    nodes.push_back(rate.quote());
  }
  return nodes;
}

// The steps from `source` up its chain to the first currency that is also on
// the target's chain, then down that chain to `target`. kNotFound if the
// chains never meet.
Result<std::vector<Step>> FindPath(
    CurrencyCode source, const Result<std::vector<ExchangeRate>>& up,
    CurrencyCode target, const Result<std::vector<ExchangeRate>>& down,
    std::chrono::year_month_day on) {
  if (!up.has_value()) {
    return std::unexpected(up.error());
  }
  if (!down.has_value()) {
    return std::unexpected(down.error());
  }
  const std::vector<CurrencyCode> up_nodes = Nodes(source, *up);
  const std::vector<CurrencyCode> down_nodes = Nodes(target, *down);
  // up_steps rates lead from the source up to the meeting currency,
  // down_steps from the target.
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
  std::vector<Step> steps;
  steps.reserve(up_steps + *down_steps);
  for (std::size_t i = 0; i < up_steps; ++i) {
    steps.push_back({
        .rate = CurrencyToQuote(up->at(i)),
        .from = up_nodes.at(i),
        .to = up_nodes.at(i + 1),
    });
  }
  for (std::size_t i = *down_steps; i > 0; --i) {
    steps.push_back({
        .rate = CurrencyToQuote(down->at(i - 1)).transform(Inverse),
        .from = down_nodes.at(i),
        .to = down_nodes.at(i - 1),
    });
  }
  return steps;
}

// 1 unit of the first currency in units of the last, times kMarketRateScale,
// each step rounded half away from zero; nullopt if a step does not fit.
std::optional<std::int64_t> ScaledUnitRate(const std::vector<Step>& steps) {
  std::optional<std::int64_t> scaled = kMarketRateScale;
  for (const Step& step : steps) {
    if (!scaled.has_value() || !step.rate.has_value()) {
      return std::nullopt;
    }
    scaled = ApplyRate(*scaled, *step.rate, 0, 0);
  }
  return scaled;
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
  const Result<std::vector<Step>> path =
      FindPath(source, Chain(source, on), target, Chain(target, on), on);
  if (!path.has_value()) {
    return std::unexpected(path.error());
  }
  const auto too_large = [&] {
    return MakeError(
        ErrorCode::kRuleViolation,
        std::format("the amount is too large to convert from {} to {}",
                    source.code(), target.code()));
  };

  std::optional<std::int64_t> scaled =
      MultiplyDivideRounded(amount.minor_units(), kExtraScale, 1);
  for (const Step& step : *path) {
    if (!scaled.has_value() || !step.rate.has_value()) {
      return too_large();
    }
    const Result<Currency> from = currencies_->Get(step.from);
    const Result<Currency> to = currencies_->Get(step.to);
    if (!from.has_value() || !to.has_value()) {
      return std::unexpected(from.has_value() ? to.error() : from.error());
    }
    scaled = ApplyRate(*scaled, *step.rate, from->minor_digits(),
                       to->minor_digits());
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

Result<RateRatio> ConversionService::MarketRate(
    CurrencyCode from, CurrencyCode to, std::chrono::year_month_day on) {
  if (from == to) {
    return RateRatio{.numerator = 1, .denominator = 1};
  }
  const Result<std::vector<Step>> path =
      FindPath(from, Chain(from, on), to, Chain(to, on), on);
  if (!path.has_value()) {
    return std::unexpected(path.error());
  }
  const std::optional<std::int64_t> forward = ScaledUnitRate(*path);
  if (forward.has_value() && *forward >= kMarketRateScale) {
    return RateRatio{.numerator = *forward, .denominator = kMarketRateScale};
  }
  // Below 1: the other direction keeps more significant digits.
  std::vector<Step> back;
  back.reserve(path->size());
  for (const Step& step : *path | std::views::reverse) {
    back.push_back({
        .rate = step.rate.transform(Inverse),
        .from = step.to,
        .to = step.from,
    });
  }
  const std::optional<std::int64_t> backward = ScaledUnitRate(back);
  if (backward.has_value() && *backward > 0) {
    return RateRatio{.numerator = kMarketRateScale, .denominator = *backward};
  }
  if (forward.has_value() && *forward > 0) {
    return RateRatio{.numerator = *forward, .denominator = kMarketRateScale};
  }
  return MakeError(
      ErrorCode::kRuleViolation,
      std::format("the exchange rate from {} to {} is out of range",
                  from.code(), to.code()));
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

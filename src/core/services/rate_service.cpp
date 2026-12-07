#include "core/services/rate_service.h"

#include <chrono>
#include <expected>
#include <format>
#include <vector>

#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/rate_feed.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "core/services/rate_chain.h"

namespace mymoney::core {
namespace {

constexpr CurrencyCode kRub("RUB");

// Later than any rate: the chains as they are now.
constexpr std::chrono::year_month_day kLatest{
    std::chrono::year{9999}, std::chrono::December, std::chrono::day{31}};

std::unexpected<Error> RootHasNoRate() {
  return MakeError(ErrorCode::kRuleViolation,
                   std::format("{} is the root of all exchange rates and has "
                               "no rate itself",
                               kRootCurrency.code()));
}

std::unexpected<Error> Cycle(CurrencyCode currency, CurrencyCode quote) {
  return MakeError(
      ErrorCode::kRuleViolation,
      std::format("the rates of {} lead back to {}: a rate of {} in {} would "
                  "form a cycle",
                  quote.code(), currency.code(), currency.code(),
                  quote.code()));
}

// The currencies a source may quote `code` in. The CBR quotes everything in
// RUB except RUB itself, which it links to EUR.
std::vector<CurrencyCode> QuotesOf(CurrencyCode code, RateSource source) {
  const CurrencyCode cbr_quote = code == kRub ? kRootCurrency : kRub;
  switch (source) {
    case RateSource::kAuto:
      return {kRootCurrency, cbr_quote};
    case RateSource::kEcb:
      return {kRootCurrency};
    case RateSource::kCbr:
      return {cbr_quote};
    case RateSource::kManual:
    case RateSource::kOff:
      return {};
  }
  return {};
}

}  // namespace

RateService::RateService(CurrencyRepository* currencies,
                         ExchangeRateRepository* rates)
    : currencies_(currencies), rates_(rates) {
  Check(currencies_ != nullptr, "RateService needs a CurrencyRepository");
  Check(rates_ != nullptr, "RateService needs an ExchangeRateRepository");
}

Result<ExchangeRate> RateService::SetManualRate(ExchangeRate::Fields fields) {
  fields.origin = RateOrigin::kManual;
  const Result<ExchangeRate> rate = ExchangeRate::Create(fields);
  if (!rate) {
    return rate;
  }
  if (rate->currency() == kRootCurrency) {
    return RootHasNoRate();
  }
  for (const CurrencyCode code : {rate->currency(), rate->quote()}) {
    if (const Result<Currency> known = currencies_->Get(code); !known) {
      return std::unexpected(known.error());
    }
  }
  const Result<bool> cycle =
      ChainReaches(*rates_, rate->quote(), rate->currency(), rate->date());
  if (!cycle) {
    return std::unexpected(cycle.error());
  }
  if (*cycle) {
    return Cycle(rate->currency(), rate->quote());
  }
  return rates_->Put(*rate).transform([&] { return *rate; });
}

Status RateService::SetRateSource(CurrencyCode code, RateSource source) {
  if (const Result<Currency> known = currencies_->Get(code); !known) {
    return std::unexpected(known.error());
  }
  if (code == kRootCurrency) {
    return RootHasNoRate();
  }
  for (const CurrencyCode quote : QuotesOf(code, source)) {
    const Result<bool> cycle = ChainReaches(*rates_, quote, code, kLatest);
    if (!cycle) {
      return std::unexpected(cycle.error());
    }
    if (*cycle) {
      return Cycle(code, quote);
    }
  }
  return currencies_->SetRateSource(code, source);
}

}  // namespace mymoney::core

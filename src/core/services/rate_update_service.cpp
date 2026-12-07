#include "core/services/rate_update_service.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <expected>
#include <format>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/rate_feed.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "core/repositories/setting_repository.h"

namespace mymoney::core {
namespace {

// EUR and RUB, the quote currencies of the feeds, both have 2 decimals.
constexpr int kQuoteMinorDigits = 2;

std::size_t Index(RateFeed feed) { return static_cast<std::size_t>(feed); }

std::string SettingKey(RateFeed feed, std::string_view name) {
  return std::format("rates.{}.{}", feed == RateFeed::kEcb ? "ecb" : "cbr",
                     name);
}

// The fetched feeds, read. A feed that was not fetched, could not be
// downloaded or could not be read has no ParsedFeed.
struct ReadFeeds {
  std::array<bool, kAllRateFeeds.size()> fetched{};
  std::array<std::optional<ParsedFeed>, kAllRateFeeds.size()> parsed;
  std::array<std::optional<std::string>, kAllRateFeeds.size()> error;

  [[nodiscard]] bool WasFetched(RateFeed feed) const {
    return fetched.at(Index(feed));
  }
  [[nodiscard]] const std::optional<ParsedFeed>& Parsed(RateFeed feed) const {
    return parsed.at(Index(feed));
  }
  [[nodiscard]] std::optional<ExchangeRate> RateOf(RateFeed feed,
                                                   CurrencyCode code) const {
    const std::optional<ParsedFeed>& feed_rates = Parsed(feed);
    return feed_rates.has_value() ? feed_rates->RateOf(code) : std::nullopt;
  }
};

ReadFeeds Read(std::span<const FetchedFeed> fetched) {
  ReadFeeds feeds;
  for (const FetchedFeed& one : fetched) {
    const std::size_t index = Index(one.feed);
    feeds.fetched.at(index) = true;
    if (!one.body.has_value()) {
      feeds.error.at(index) =
          std::format("the {} feed could not be downloaded: {}",
                      RateFeedName(one.feed), one.body.error().message);
      continue;
    }
    Result<ParsedFeed> parsed = ParseRateFeed(one.feed, *one.body);
    if (!parsed) {
      feeds.error.at(index) = parsed.error().message;
      continue;
    }
    feeds.parsed.at(index) = std::move(*parsed);
    feeds.error.at(index).reset();
  }
  return feeds;
}

// What the rate sources take from the feeds.
struct Choice {
  std::vector<ExchangeRate> rates;
  std::vector<CurrencyCode> without_feed;
  std::vector<std::string> problems;
};

class Chooser {
 public:
  // `feeds` must outlive the chooser.
  Chooser(const ReadFeeds* feeds, ExchangeRateRepository* rates)
      : feeds_(feeds), rates_(rates) {}

  Result<Choice> Choose(std::span<const Currency> currencies) {
    Choice choice;
    for (const Currency& currency : currencies) {
      if (currency.code() == kRootCurrency) {
        continue;
      }
      switch (currency.rate_source()) {
        case RateSource::kEcb:
          FromOnly(RateFeed::kEcb, currency.code(), choice);
          break;
        case RateSource::kCbr:
          FromOnly(RateFeed::kCbr, currency.code(), choice);
          break;
        case RateSource::kAuto:
          if (Status status = Auto(currency.code(), choice); !status) {
            return std::unexpected(status.error());
          }
          break;
        case RateSource::kManual:
        case RateSource::kOff:
          break;
      }
    }
    return choice;
  }

 private:
  void FromOnly(RateFeed feed, CurrencyCode code, Choice& choice) const {
    if (!feeds_->Parsed(feed).has_value()) {
      return;  // the feed's own problem is reported once
    }
    if (const std::optional<ExchangeRate> rate = feeds_->RateOf(feed, code)) {
      choice.rates.push_back(*rate);
      return;
    }
    choice.problems.push_back(std::format("the {} feed has no rate for {}",
                                          RateFeedName(feed), code.code()));
  }

  Status Auto(CurrencyCode code, Choice& choice) const {
    if (const auto ecb = feeds_->RateOf(RateFeed::kEcb, code)) {
      choice.rates.push_back(*ecb);
      return {};
    }
    const bool ecb_read = feeds_->Parsed(RateFeed::kEcb).has_value();
    if (const auto cbr = feeds_->RateOf(RateFeed::kCbr, code)) {
      if (!ecb_read) {
        // Without the ECB feed it is unknown whether the ECB still has the
        // currency: one that came from the ECB stays with it.
        const Result<std::optional<ExchangeRate>> latest =
            rates_->GetLatest(code, cbr->date());
        if (!latest) {
          return std::unexpected(latest.error());
        }
        if (latest->has_value() && (*latest)->origin() == RateOrigin::kEcb) {
          return {};
        }
      }
      choice.rates.push_back(*cbr);
      return {};
    }
    if (ecb_read && feeds_->Parsed(RateFeed::kCbr).has_value()) {
      choice.without_feed.push_back(code);
    }
    return {};
  }

  const ReadFeeds* feeds_;
  ExchangeRateRepository* rates_;
};

// Whether storing `rate` would close a cycle: its quote currency's chain on
// that day leads back to its currency.
Result<bool> WouldFormCycle(ExchangeRateRepository& rates,
                            const ExchangeRate& rate) {
  std::set<CurrencyCode> seen;
  CurrencyCode current = rate.quote();
  while (current != rate.currency()) {
    if (!seen.insert(current).second) {
      return false;  // an old cycle elsewhere; conversion reports it
    }
    const Result<std::optional<ExchangeRate>> next =
        rates.GetLatest(current, rate.date());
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

// Records each fetched feed's outcome in the settings; a feed's error is also
// a problem of the report.
Status RecordOutcomes(SettingRepository& settings, const ReadFeeds& feeds,
                      std::chrono::year_month_day today,
                      RateUpdateReport& report) {
  for (const RateFeed feed : kAllRateFeeds) {
    if (!feeds.WasFetched(feed)) {
      continue;
    }
    const std::optional<std::string>& error = feeds.error.at(Index(feed));
    Status status = settings.Set(SettingKey(feed, "last_error"),
                                 error.value_or(std::string()));
    if (status && !error.has_value()) {
      status =
          settings.Set(SettingKey(feed, "last_success"), FormatDate(today));
    }
    if (!status) {
      return status;
    }
    if (error.has_value()) {
      report.problems.push_back(*error);
    }
  }
  return {};
}

// Adds the quote currencies of `rates` that are not known yet (EUR, RUB).
// Returns whether it added any.
Result<bool> AddMissingQuotes(CurrencyRepository& currencies,
                              std::span<const Currency> known,
                              std::span<const ExchangeRate> rates,
                              RateUpdateReport& report) {
  bool added = false;
  for (const ExchangeRate& rate : rates) {
    if (std::ranges::contains(known, rate.quote(), &Currency::code) ||
        std::ranges::contains(report.added_currencies, rate.quote())) {
      continue;
    }
    const Status status = currencies.Add(
        Currency::Create(rate.quote(), kQuoteMinorDigits).value());
    if (!status) {
      return std::unexpected(status.error());
    }
    report.added_currencies.push_back(rate.quote());
    added = true;
  }
  return added;
}

// Chooses the rates. A chosen rate quoted in a currency not known yet makes
// it known, and the choice is repeated: the new currency (RUB) may need a
// rate itself.
Result<Choice> ChooseAddingQuotes(CurrencyRepository& currencies,
                                  Chooser& chooser, RateUpdateReport& report) {
  while (true) {
    const Result<std::vector<Currency>> known = currencies.List();
    if (!known) {
      return std::unexpected(known.error());
    }
    Result<Choice> choice = chooser.Choose(*known);
    if (!choice) {
      return choice;
    }
    const Result<bool> added =
        AddMissingQuotes(currencies, *known, choice->rates, report);
    if (!added) {
      return std::unexpected(added.error());
    }
    if (!*added) {
      return choice;
    }
  }
}

// Stores the chosen rates that are news. A manual rate of the same day stays,
// an unchanged rate is skipped, and one that would close a cycle is a problem.
Status StoreNew(ExchangeRateRepository& rates,
                std::span<const ExchangeRate> chosen,
                RateUpdateReport& report) {
  for (const ExchangeRate& rate : chosen) {
    const Result<std::optional<ExchangeRate>> existing =
        rates.GetLatest(rate.currency(), rate.date());
    if (!existing) {
      return std::unexpected(existing.error());
    }
    if (existing->has_value() && (*existing)->date() == rate.date() &&
        ((*existing)->origin() == RateOrigin::kManual || **existing == rate)) {
      continue;
    }
    const Result<bool> cycle = WouldFormCycle(rates, rate);
    if (!cycle) {
      return std::unexpected(cycle.error());
    }
    if (*cycle) {
      report.problems.push_back(std::format(
          "the {} rate of {} was not stored: the rates of {} lead back to it",
          rate.origin() == RateOrigin::kEcb ? "ECB" : "CBR",
          rate.currency().code(), rate.quote().code()));
      continue;
    }
    if (Status status = rates.Put(rate); !status) {
      return status;
    }
    report.stored.push_back(rate);
  }
  return {};
}

}  // namespace

RateUpdateService::RateUpdateService(CurrencyRepository* currencies,
                                     ExchangeRateRepository* rates,
                                     SettingRepository* settings)
    : currencies_(currencies), rates_(rates), settings_(settings) {
  Check(currencies_ != nullptr, "RateUpdateService needs a CurrencyRepository");
  Check(rates_ != nullptr, "RateUpdateService needs an ExchangeRateRepository");
  Check(settings_ != nullptr, "RateUpdateService needs a SettingRepository");
}

Result<std::optional<RateFeed>> RateUpdateService::NextFeed(
    std::span<const FetchedFeed> fetched) {
  const Result<std::vector<Currency>> currencies = currencies_->List();
  if (!currencies) {
    return std::unexpected(currencies.error());
  }
  const ReadFeeds feeds = Read(fetched);
  std::array<bool, kAllRateFeeds.size()> wanted{};
  for (const Currency& currency : *currencies) {
    if (currency.code() == kRootCurrency) {
      continue;
    }
    switch (currency.rate_source()) {
      case RateSource::kEcb:
        wanted.at(Index(RateFeed::kEcb)) = true;
        break;
      case RateSource::kCbr:
        wanted.at(Index(RateFeed::kCbr)) = true;
        break;
      case RateSource::kAuto:
        wanted.at(Index(RateFeed::kEcb)) = true;
        // Known only once the ECB feed was fetched: does it have the currency?
        if (feeds.WasFetched(RateFeed::kEcb) &&
            !feeds.RateOf(RateFeed::kEcb, currency.code()).has_value()) {
          wanted.at(Index(RateFeed::kCbr)) = true;
        }
        break;
      case RateSource::kManual:
      case RateSource::kOff:
        break;
    }
  }
  for (const RateFeed feed : kAllRateFeeds) {
    if (wanted.at(Index(feed)) && !feeds.WasFetched(feed)) {
      return feed;
    }
  }
  return std::nullopt;
}

Result<RateUpdateReport> RateUpdateService::Store(
    std::span<const FetchedFeed> fetched, std::chrono::year_month_day today) {
  const ReadFeeds feeds = Read(fetched);
  RateUpdateReport report;
  if (Status status = RecordOutcomes(*settings_, feeds, today, report);
      !status) {
    return std::unexpected(status.error());
  }
  Chooser chooser(&feeds, rates_);
  Result<Choice> choice = ChooseAddingQuotes(*currencies_, chooser, report);
  if (!choice) {
    return std::unexpected(choice.error());
  }
  report.without_feed = std::move(choice->without_feed);
  report.problems.insert(report.problems.end(), choice->problems.begin(),
                         choice->problems.end());
  if (Status status = StoreNew(*rates_, choice->rates, report); !status) {
    return std::unexpected(status.error());
  }
  return report;
}

Result<RateFeedStatus> RateUpdateService::FeedStatus(RateFeed feed) {
  const Result<std::optional<std::string>> success =
      settings_->Get(SettingKey(feed, "last_success"));
  if (!success) {
    return std::unexpected(success.error());
  }
  const Result<std::optional<std::string>> error =
      settings_->Get(SettingKey(feed, "last_error"));
  if (!error) {
    return std::unexpected(error.error());
  }
  RateFeedStatus status;
  if (success->has_value()) {
    const Result<std::chrono::year_month_day> date = ParseDate(**success);
    if (date) {
      status.last_success = *date;
    }
  }
  status.last_error = error->value_or(std::string());
  return status;
}

}  // namespace mymoney::core

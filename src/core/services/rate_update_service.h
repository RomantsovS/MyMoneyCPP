#ifndef MYMONEY_CORE_SERVICES_RATE_UPDATE_SERVICE_H_
#define MYMONEY_CORE_SERVICES_RATE_UPDATE_SERVICE_H_

#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/rate_feed.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "core/repositories/setting_repository.h"

namespace mymoney::core {

// One feed as the transport got it: the response body, or why it could not
// be downloaded.
struct FetchedFeed {
  RateFeed feed;
  Result<std::string> body;
};

// What an update did, for the status line and the CLI.
struct RateUpdateReport {
  // The rates that were new or changed, in currency order.
  std::vector<ExchangeRate> stored;
  // Quote currencies added because a chain needs them (EUR, RUB).
  std::vector<CurrencyCode> added_currencies;
  // Auto currencies that no feed has: they need rates entered by hand.
  std::vector<CurrencyCode> without_feed;
  // Feeds that could not be downloaded or read, and ECB/CBR currencies their
  // feed does not have.
  std::vector<std::string> problems;

  friend bool operator==(const RateUpdateReport&,
                         const RateUpdateReport&) = default;
};

// The outcome of a feed's downloads, kept in the settings.
struct RateFeedStatus {
  std::optional<std::chrono::year_month_day> last_success;
  std::string last_error;  // of the last attempt; empty if it worked

  friend bool operator==(const RateFeedStatus&,
                         const RateFeedStatus&) = default;
};

// The rules of downloading rates (ADR-0020); the transport (Qt Network in the
// app, a file in the CLI) only fetches what this service names:
//
//   std::vector<FetchedFeed> fetched;
//   while (auto feed = service.NextFeed(fetched).value()) {
//     fetched.push_back({*feed, Download(RateFeedUrl(*feed))});
//   }
//   service.Store(fetched, today);
//
// Each currency's rate source decides where its rate comes from:
// - Auto: the ECB if its feed has the currency, otherwise the CBR. When the
//   ECB feed is missing (not fetched or unreadable), a currency whose latest
//   rate came from the ECB is left alone rather than switched to the CBR.
// - ECB / CBR: only that feed. Manual / Off: never downloaded.
// The root currency (EUR) never gets a rate. A downloaded rate never replaces
// a manual rate of the same day.
class RateUpdateService {
 public:
  // None may be null; all must outlive the service.
  RateUpdateService(CurrencyRepository* currencies,
                    ExchangeRateRepository* rates, SettingRepository* settings);

  // The next feed to fetch, given the feeds fetched so far (ECB before CBR:
  // whether an Auto currency needs the CBR depends on the ECB feed), or
  // nullopt when nothing more is needed.
  [[nodiscard]] Result<std::optional<RateFeed>> NextFeed(
      std::span<const FetchedFeed> fetched);

  // Reads the fetched feeds, stores the rates each currency's source takes
  // from them, and records each feed's outcome under `today`. Problems with a
  // feed are reported, not returned as errors; errors are storage errors.
  [[nodiscard]] Result<RateUpdateReport> Store(
      std::span<const FetchedFeed> fetched, std::chrono::year_month_day today);

  [[nodiscard]] Result<RateFeedStatus> FeedStatus(RateFeed feed);

 private:
  CurrencyRepository* currencies_;
  ExchangeRateRepository* rates_;
  SettingRepository* settings_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_RATE_UPDATE_SERVICE_H_

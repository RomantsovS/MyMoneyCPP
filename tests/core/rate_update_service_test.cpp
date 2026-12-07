#include "core/services/rate_update_service.h"

#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/fakes/in_memory_repositories.h"
#include "core/money.h"
#include "core/rate_feed.h"
#include "core/rate_feed_samples.h"
#include "core/services/conversion_service.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

constexpr CurrencyCode kRub("RUB");
constexpr CurrencyCode kKzt("KZT");
constexpr CurrencyCode kGbp("GBP");
constexpr CurrencyCode kUsdt("USDT");

class RateUpdateServiceTest : public ::testing::Test {
 protected:
  static constexpr std::chrono::year_month_day kToday{
      std::chrono::year{2026}, std::chrono::month{12}, std::chrono::day{7}};

  void AddCurrency(CurrencyCode code, RateSource source = RateSource::kAuto) {
    currencies_.Add(Currency::Create(code, 2, source).value()).value();
  }

  // What the server answers for each feed; a feed not listed fails.
  void Serve(RateFeed feed, std::string body) {
    responses_.insert_or_assign(feed, std::move(body));
  }

  // The transport loop of the app and the CLI. Remembers the feeds asked for.
  RateUpdateReport Update() {
    std::vector<FetchedFeed> fetched;
    requested_.clear();
    while (true) {
      const Result<std::optional<RateFeed>> next = service_.NextFeed(fetched);
      EXPECT_TRUE(next.has_value()) << next.error().message;
      if (!next.has_value() || !next->has_value()) {
        break;
      }
      const RateFeed feed = **next;
      requested_.push_back(feed);
      const auto response = responses_.find(feed);
      fetched.push_back({
          .feed = feed,
          .body = response != responses_.end()
                      ? Result<std::string>(response->second)
                      : MakeError(ErrorCode::kStorage, "timed out"),
      });
    }
    Result<RateUpdateReport> report = service_.Store(fetched, kToday);
    EXPECT_TRUE(report.has_value()) << report.error().message;
    return report.value_or(RateUpdateReport{});
  }

  std::optional<ExchangeRate> Latest(CurrencyCode code) {
    return rates_.GetLatest(code, kToday).value();
  }

  InMemoryCurrencyRepository currencies_;
  InMemoryExchangeRateRepository rates_{&currencies_};
  InMemorySettingRepository settings_;
  RateUpdateService service_{&currencies_, &rates_, &settings_};
  std::map<RateFeed, std::string> responses_{
      {RateFeed::kEcb, std::string(kEcbFeed)},
      {RateFeed::kCbr, std::string(kCbrFeed)},
  };
  std::vector<RateFeed> requested_;
};

TEST_F(RateUpdateServiceTest, AsksOnlyTheEcbWhenItHasEveryCurrency) {
  AddCurrency(kEur);
  AddCurrency(kUsd);

  const RateUpdateReport report = Update();

  EXPECT_EQ(requested_, std::vector<RateFeed>{RateFeed::kEcb});
  ASSERT_EQ(report.stored.size(), 1U);
  EXPECT_EQ(report.stored.front().currency(), kUsd);
  EXPECT_EQ(Latest(kUsd).transform(&ExchangeRate::origin), RateOrigin::kEcb);
  EXPECT_TRUE(report.problems.empty());
}

TEST_F(RateUpdateServiceTest, AutoTakesTheCbrForWhatTheEcbLacks) {
  for (const CurrencyCode code : {kEur, kUsd, kRub, kKzt}) {
    AddCurrency(code);
  }

  const RateUpdateReport report = Update();

  EXPECT_EQ(requested_,
            (std::vector<RateFeed>{RateFeed::kEcb, RateFeed::kCbr}));
  EXPECT_EQ(Latest(kUsd).transform(&ExchangeRate::origin),
            RateOrigin::kEcb);  // the CBR has it too
  EXPECT_EQ(Latest(kKzt).transform(&ExchangeRate::origin), RateOrigin::kCbr);
  EXPECT_EQ(Latest(kRub).transform(&ExchangeRate::quote), kEur);
  EXPECT_EQ(report.stored.size(), 3U);
  EXPECT_FALSE(Latest(kEur).has_value());  // the root has no rate
}

TEST_F(RateUpdateServiceTest, AfterAnUpdateTheChainsConnectEveryCurrency) {
  for (const CurrencyCode code : {kEur, kUsd, kRub, kKzt}) {
    AddCurrency(code);
  }

  Update();

  // KZT -> RUB -> EUR -> USD, as in the conversion tests.
  ConversionService conversion(&currencies_, &rates_);
  EXPECT_EQ(conversion.Convert(Money(1'234'567, kKzt), kUsd, kToday),
            Usd(2'694));
}

TEST_F(RateUpdateServiceTest, AddsTheQuoteCurrenciesAChainNeeds) {
  AddCurrency(kKzt);

  const RateUpdateReport report = Update();

  // KZT is quoted in RUB, and RUB in EUR.
  EXPECT_EQ(report.added_currencies, (std::vector<CurrencyCode>{kRub, kEur}));
  EXPECT_EQ(currencies_.Get(kRub)->minor_digits(), 2);
  EXPECT_EQ(Latest(kKzt).transform(&ExchangeRate::quote), kRub);
  EXPECT_EQ(Latest(kRub).transform(&ExchangeRate::quote), kEur);
}

TEST_F(RateUpdateServiceTest, ASourceOfOneFeedUsesOnlyThatFeed) {
  AddCurrency(kEur);
  AddCurrency(kRub, RateSource::kCbr);
  AddCurrency(kUsd, RateSource::kCbr);

  Update();

  EXPECT_EQ(requested_, std::vector<RateFeed>{RateFeed::kCbr});
  // The CBR's own USD rate: "1 USD = 83.38 RUB".
  EXPECT_EQ(Latest(kUsd), ExchangeRate::Create({
                                                   .currency = kUsd,
                                                   .quote = kRub,
                                                   .date = Date(2026, 12, 5),
                                                   .base = RateBase::kCurrency,
                                                   .units = 1,
                                                   .value = 8'338'000'000,
                                                   .origin = RateOrigin::kCbr,
                                               })
                              .value());
}

TEST_F(RateUpdateServiceTest, ACurrencyItsFeedLacksIsAProblem) {
  AddCurrency(kEur);
  AddCurrency(kRub);
  AddCurrency(kGbp, RateSource::kCbr);

  const RateUpdateReport report = Update();

  EXPECT_EQ(report.problems,
            std::vector<std::string>{"the CBR feed has no rate for GBP"});
  EXPECT_FALSE(Latest(kGbp).has_value());
}

TEST_F(RateUpdateServiceTest, AutoCurrenciesNoFeedHasNeedManualRates) {
  AddCurrency(kEur);
  AddCurrency(kUsdt);

  const RateUpdateReport report = Update();

  EXPECT_EQ(requested_,
            (std::vector<RateFeed>{RateFeed::kEcb, RateFeed::kCbr}));
  EXPECT_EQ(report.without_feed, std::vector<CurrencyCode>{kUsdt});
  EXPECT_TRUE(report.problems.empty());
}

TEST_F(RateUpdateServiceTest, ManualAndOffAreNeverDownloaded) {
  AddCurrency(kEur);
  AddCurrency(kUsd, RateSource::kManual);
  AddCurrency(kGbp, RateSource::kOff);

  const RateUpdateReport report = Update();

  EXPECT_TRUE(requested_.empty());
  EXPECT_EQ(report, RateUpdateReport{});
}

TEST_F(RateUpdateServiceTest, ADownloadNeverReplacesAManualRate) {
  AddCurrency(kEur);
  AddCurrency(kUsd);
  const ExchangeRate manual =
      ExchangeRate::Create({
                               .currency = kUsd,
                               .quote = kEur,
                               .date = Date(2026, 12, 4),
                               .base = RateBase::kQuote,
                               .value = 107'000'000,
                               .origin = RateOrigin::kManual,
                           })
          .value();
  ASSERT_TRUE(rates_.Put(manual));

  const RateUpdateReport report = Update();

  EXPECT_TRUE(report.stored.empty());
  EXPECT_EQ(Latest(kUsd), manual);
}

TEST_F(RateUpdateServiceTest, AnUnchangedRateIsNotReportedAgain) {
  AddCurrency(kEur);
  AddCurrency(kUsd);
  ASSERT_EQ(Update().stored.size(), 1U);

  EXPECT_TRUE(Update().stored.empty());
}

TEST_F(RateUpdateServiceTest, WithoutTheEcbAnEcbCurrencyIsNotSwitched) {
  for (const CurrencyCode code : {kEur, kUsd, kRub, kKzt}) {
    AddCurrency(code);
  }
  Update();  // USD from the ECB
  responses_.erase(RateFeed::kEcb);
  Serve(RateFeed::kCbr,
        CbrFeed("06.12.2026", CbrRate("EUR", "1", "90,5") +
                                  CbrRate("USD", "1", "83,5") +
                                  CbrRate("KZT", "100", "18,3")));

  const RateUpdateReport report = Update();

  EXPECT_EQ(requested_,
            (std::vector<RateFeed>{RateFeed::kEcb, RateFeed::kCbr}));
  EXPECT_EQ(report.problems,
            std::vector<std::string>{
                "the ECB feed could not be downloaded: timed out"});
  EXPECT_EQ(Latest(kUsd).transform(&ExchangeRate::origin), RateOrigin::kEcb);
  EXPECT_EQ(Latest(kKzt).transform(&ExchangeRate::date), Date(2026, 12, 6));
  EXPECT_EQ(report.stored.size(), 2U);  // RUB and KZT
}

TEST_F(RateUpdateServiceTest, WithoutTheEcbANewCurrencyTakesTheCbr) {
  for (const CurrencyCode code : {kEur, kUsd, kRub}) {
    AddCurrency(code);
  }
  responses_.erase(RateFeed::kEcb);

  Update();

  EXPECT_EQ(Latest(kUsd).transform(&ExchangeRate::origin), RateOrigin::kCbr);
}

TEST_F(RateUpdateServiceTest, AnUnreadableFeedIsReportedNotAnError) {
  AddCurrency(kEur);
  AddCurrency(kUsd, RateSource::kEcb);
  Serve(RateFeed::kEcb, "<html>Service unavailable</html>");

  const RateUpdateReport report = Update();

  ASSERT_EQ(report.problems.size(), 1U);
  EXPECT_TRUE(report.problems.front().starts_with("the ECB feed"));
  EXPECT_FALSE(Latest(kUsd).has_value());
}

TEST_F(RateUpdateServiceTest, RecordsTheOutcomeOfEachFeed) {
  AddCurrency(kEur);
  AddCurrency(kKzt);
  responses_.erase(RateFeed::kCbr);

  Update();

  EXPECT_EQ(service_.FeedStatus(RateFeed::kEcb),
            (RateFeedStatus{.last_success = kToday, .last_error = ""}));
  EXPECT_EQ(service_.FeedStatus(RateFeed::kCbr),
            (RateFeedStatus{
                .last_success = std::nullopt,
                .last_error = "the CBR feed could not be downloaded: timed out",
            }));

  Serve(RateFeed::kCbr, std::string(kCbrFeed));
  Update();

  EXPECT_EQ(service_.FeedStatus(RateFeed::kCbr),
            (RateFeedStatus{.last_success = kToday, .last_error = ""}));
}

TEST_F(RateUpdateServiceTest, ARateThatWouldCloseACycleIsNotStored) {
  AddCurrency(kEur);
  AddCurrency(kKzt, RateSource::kCbr);
  AddCurrency(kRub, RateSource::kManual);
  // A manual rate quotes RUB in KZT; the CBR quotes KZT in RUB.
  ASSERT_TRUE(rates_.Put(ExchangeRate::Create({
                                                  .currency = kRub,
                                                  .quote = kKzt,
                                                  .date = Date(2026, 12, 1),
                                                  .value = 548'000'000,
                                              })
                             .value()));

  const RateUpdateReport report = Update();

  EXPECT_FALSE(Latest(kKzt).has_value());
  EXPECT_EQ(report.problems,
            std::vector<std::string>{"the CBR rate of KZT was not stored: the "
                                     "rates of RUB lead back to it"});
}

}  // namespace
}  // namespace mymoney::core::test

#include "core/rate_feed.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/rate_feed_samples.h"
#include "core/test_util.h"

namespace mymoney::core {
namespace {

using test::CbrFeed;
using test::CbrRate;
using test::Date;
using test::EcbFeed;
using test::EcbRate;
using test::kEur;
using test::kUsd;

constexpr CurrencyCode kRub("RUB");
constexpr CurrencyCode kKzt("KZT");

ExchangeRate Rate(const ExchangeRate::Fields& fields) {
  return ExchangeRate::Create(fields).value();
}

// The value of `code` in a one-row ECB feed, or the error.
Result<std::int64_t> EcbValue(std::string_view rate) {
  return ParseRateFeed(RateFeed::kEcb,
                       EcbFeed("2026-12-04", EcbRate("USD", rate)))
      .transform(
          [](const ParsedFeed& feed) { return feed.rates.front().value(); });
}

TEST(RateFeedTest, ReadsTheEcbFeed) {
  const Result<ParsedFeed> feed = ParseRateFeed(RateFeed::kEcb, test::kEcbFeed);

  ASSERT_TRUE(feed.has_value()) << feed.error().message;
  EXPECT_EQ(feed->feed, RateFeed::kEcb);
  EXPECT_EQ(feed->date, Date(2026, 12, 4));
  ASSERT_EQ(feed->rates.size(), 5U);
  // "1 EUR = 1.0801 USD".
  EXPECT_EQ(feed->RateOf(kUsd), Rate({
                                    .currency = kUsd,
                                    .quote = kEur,
                                    .date = Date(2026, 12, 4),
                                    .base = RateBase::kQuote,
                                    .units = 1,
                                    .value = 108'010'000,
                                    .origin = RateOrigin::kEcb,
                                }));
  EXPECT_EQ(feed->RateOf(CurrencyCode("JPY")).transform(&ExchangeRate::value),
            17'395'000'000);
  EXPECT_EQ(feed->RateOf(CurrencyCode("GBP")).transform(&ExchangeRate::value),
            83'965'000);
  EXPECT_EQ(feed->RateOf(CurrencyCode("IDR")).transform(&ExchangeRate::value),
            1'785'243'000'000);
  EXPECT_FALSE(feed->RateOf(kRub).has_value());
}

TEST(RateFeedTest, ReadsTheCbrFeed) {
  const Result<ParsedFeed> feed = ParseRateFeed(RateFeed::kCbr, test::kCbrFeed);

  ASSERT_TRUE(feed.has_value()) << feed.error().message;
  EXPECT_EQ(feed->feed, RateFeed::kCbr);
  EXPECT_EQ(feed->date, Date(2026, 12, 5));
  ASSERT_EQ(feed->rates.size(), 5U);
  // "100 KZT = 18.2363 RUB", as published.
  EXPECT_EQ(feed->RateOf(kKzt), Rate({
                                    .currency = kKzt,
                                    .quote = kRub,
                                    .date = Date(2026, 12, 5),
                                    .base = RateBase::kCurrency,
                                    .units = 100,
                                    .value = 1'823'630'000,
                                    .origin = RateOrigin::kCbr,
                                }));
  EXPECT_EQ(feed->RateOf(CurrencyCode("IDR")).transform(&ExchangeRate::units),
            10'000);
  EXPECT_EQ(feed->RateOf(kUsd).transform(&ExchangeRate::value), 8'338'000'000);
}

// "1 EUR = 90.2736 RUB" links RUB to the root: it is RUB's rate.
TEST(RateFeedTest, TheCbrEuroRowIsTheRubleRate) {
  const Result<ParsedFeed> feed = ParseRateFeed(RateFeed::kCbr, test::kCbrFeed);

  ASSERT_TRUE(feed.has_value()) << feed.error().message;
  EXPECT_FALSE(feed->RateOf(kEur).has_value());
  EXPECT_EQ(feed->RateOf(kRub), Rate({
                                    .currency = kRub,
                                    .quote = kEur,
                                    .date = Date(2026, 12, 5),
                                    .base = RateBase::kQuote,
                                    .units = 1,
                                    .value = 9'027'360'000,
                                    .origin = RateOrigin::kCbr,
                                }));
}

TEST(RateFeedTest, DetectsTheFeedByItsRootElement) {
  EXPECT_EQ(DetectRateFeed(test::kEcbFeed), RateFeed::kEcb);
  EXPECT_EQ(DetectRateFeed(test::kCbrFeed), RateFeed::kCbr);
  for (const std::string_view text :
       {"", "<html><body>Service unavailable</body></html>", "ValCurs"}) {
    const Result<RateFeed> feed = DetectRateFeed(text);
    ASSERT_FALSE(feed.has_value()) << "detected: " << text;
    EXPECT_EQ(feed.error().code, ErrorCode::kInvalidArgument);
  }
}

TEST(RateFeedTest, ReadsValuesExactlyWithUpToEightDecimals) {
  EXPECT_EQ(EcbValue("1"), 100'000'000);
  EXPECT_EQ(EcbValue("0.00000001"), 1);
  EXPECT_EQ(EcbValue("9999999999.99999999"), 999'999'999'999'999'999);
  for (const std::string_view bad : {
           "",
           "1,08",
           "1.",
           ".5",
           "-1.08",
           "1.000000001",
           "0",
           "0.0",
           "12345678901",
           "1e3",
           " 1.08",
       }) {
    const Result<std::int64_t> value = EcbValue(bad);
    ASSERT_FALSE(value.has_value()) << "accepted: '" << bad << "'";
    EXPECT_EQ(value.error().code, ErrorCode::kInvalidArgument);
  }
}

TEST(RateFeedTest, SkipsRowsWhoseCodeIsNotACurrencyCode) {
  const Result<ParsedFeed> ecb = ParseRateFeed(
      RateFeed::kEcb,
      EcbFeed("2026-12-04", EcbRate("usd", "1.08") + EcbRate("USD", "1.08")));
  const Result<ParsedFeed> cbr = ParseRateFeed(
      RateFeed::kCbr, CbrFeed("05.12.2026", CbrRate("X1", "1", "1,5") +
                                                CbrRate("USD", "1", "83,38")));

  ASSERT_TRUE(ecb.has_value()) << ecb.error().message;
  EXPECT_EQ(ecb->rates.size(), 1U);
  ASSERT_TRUE(cbr.has_value()) << cbr.error().message;
  EXPECT_EQ(cbr->rates.size(), 1U);
}

TEST(RateFeedTest, RejectsBrokenFeeds) {
  const std::string usd = CbrRate("USD", "1", "83,38");
  const std::vector<std::pair<RateFeed, std::string>> cases{
      {RateFeed::kCbr, std::string(test::kEcbFeed)},  // the other feed
      {RateFeed::kEcb, "<html>Service unavailable</html>"},
      {RateFeed::kEcb, EcbFeed("04.12.2026", EcbRate("USD", "1.08"))},
      {RateFeed::kEcb, EcbFeed("2026-12-04", "")},  // no rates
      {RateFeed::kCbr, CbrFeed("2026-12-05", usd)},
      {RateFeed::kCbr, CbrFeed("31.02.2026", usd)},
      {RateFeed::kCbr, CbrFeed("05.12.2026", CbrRate("USD", "1", "83.38"))},
      {RateFeed::kCbr, CbrFeed("05.12.2026", CbrRate("USD", "0", "83,38"))},
      {
          RateFeed::kCbr,
          CbrFeed("05.12.2026",
                  "<Valute><CharCode>USD</CharCode>"
                  "<Value>83,38</Value></Valute>"),
      },
      {RateFeed::kCbr, CbrFeed("05.12.2026", "<Valute><CharCode>USD")},
  };
  for (const auto& [feed, text] : cases) {
    const Result<ParsedFeed> parsed = ParseRateFeed(feed, text);

    ASSERT_FALSE(parsed.has_value()) << "accepted: " << text;
    EXPECT_EQ(parsed.error().code, ErrorCode::kInvalidArgument);
  }
}

}  // namespace
}  // namespace mymoney::core

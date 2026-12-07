#include "core/exchange_rate.h"

#include <chrono>
#include <cstdint>
#include <optional>

#include <gtest/gtest.h>

#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

constexpr CurrencyCode kKzt("KZT");
constexpr CurrencyCode kRub("RUB");

ExchangeRate::Fields KztRate() {
  // CBR: 100 KZT = 18.2363 RUB.
  return {
      .currency = kKzt,
      .quote = kRub,
      .date = Date(2026, 12, 5),
      .base = RateBase::kCurrency,
      .units = 100,
      .value = 1'823'630'000,
      .origin = RateOrigin::kCbr,
  };
}

TEST(ExchangeRateTest, KeepsTheRateAsPublished) {
  const Result<ExchangeRate> rate = ExchangeRate::Create(KztRate());

  ASSERT_TRUE(rate.has_value()) << rate.error().message;
  EXPECT_EQ(rate->currency(), kKzt);
  EXPECT_EQ(rate->quote(), kRub);
  EXPECT_EQ(rate->date(), Date(2026, 12, 5));
  EXPECT_EQ(rate->base(), RateBase::kCurrency);
  EXPECT_EQ(rate->units(), 100);
  EXPECT_EQ(rate->value(), 1'823'630'000);
  EXPECT_EQ(rate->origin(), RateOrigin::kCbr);
}

TEST(ExchangeRateTest, RejectsACurrencyQuotedAgainstItself) {
  ExchangeRate::Fields fields = KztRate();
  fields.quote = kKzt;

  EXPECT_EQ(ExchangeRate::Create(fields).error().code,
            ErrorCode::kInvalidArgument);
}

TEST(ExchangeRateTest, RejectsAnInvalidDate) {
  ExchangeRate::Fields fields = KztRate();
  fields.date = Date(2026, 2, 30);

  EXPECT_EQ(ExchangeRate::Create(fields).error().code,
            ErrorCode::kInvalidArgument);
}

TEST(ExchangeRateTest, RejectsUnitsAndValuesThatAreNotPositive) {
  for (const std::int64_t bad : {0, -1}) {
    ExchangeRate::Fields units = KztRate();
    units.units = bad;
    EXPECT_EQ(ExchangeRate::Create(units).error().code,
              ErrorCode::kInvalidArgument);

    ExchangeRate::Fields value = KztRate();
    value.value = bad;
    EXPECT_EQ(ExchangeRate::Create(value).error().code,
              ErrorCode::kInvalidArgument);
  }
}

TEST(ExchangeRateTest, DescribesTheRateAsPublished) {
  EXPECT_EQ(DescribeRate(ExchangeRate::Create(KztRate()).value()),
            "100 KZT = 18.2363 RUB");

  ExchangeRate::Fields usd = KztRate();
  usd.currency = CurrencyCode("USD");
  usd.quote = CurrencyCode("EUR");
  usd.base = RateBase::kQuote;
  usd.units = 1;
  usd.value = 108'010'000;
  EXPECT_EQ(DescribeRate(ExchangeRate::Create(usd).value()),
            "1 EUR = 1.0801 USD");
}

TEST(ExchangeRateTest, ParsesAndFormatsValuesExactly) {
  EXPECT_EQ(ParseRateValue("0,9995", ','),
            std::optional<std::int64_t>(99'950'000));
  EXPECT_EQ(ParseRateValue("90", '.'),
            std::optional<std::int64_t>(9'000'000'000));
  EXPECT_EQ(ParseRateValue("0.123456789", '.'), std::nullopt);  // 9 decimals
  EXPECT_EQ(ParseRateValue("1,5", '.'), std::nullopt);

  EXPECT_EQ(FormatRateValue(99'950'000), "0.9995");
  EXPECT_EQ(FormatRateValue(9'000'000'000), "90");
  EXPECT_EQ(FormatRateValue(1), "0.00000001");
}

TEST(ExchangeRateTest, ARateIsOldAfterAWeekUnlessTheSourceIsOff) {
  const std::chrono::year_month_day rate_date = Date(2026, 12, 4);

  EXPECT_FALSE(IsRateOld(rate_date, RateSource::kAuto, Date(2026, 12, 11)));
  EXPECT_TRUE(IsRateOld(rate_date, RateSource::kAuto, Date(2026, 12, 12)));
  EXPECT_TRUE(IsRateOld(rate_date, RateSource::kManual, Date(2026, 12, 12)));
  EXPECT_FALSE(IsRateOld(rate_date, RateSource::kOff, Date(2027, 1, 1)));
}

}  // namespace
}  // namespace mymoney::core::test

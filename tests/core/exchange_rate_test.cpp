#include "core/exchange_rate.h"

#include <chrono>

#include <gtest/gtest.h>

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

}  // namespace
}  // namespace mymoney::core::test

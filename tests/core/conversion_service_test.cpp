#include "core/services/conversion_service.h"

#include <chrono>
#include <cstdint>
#include <limits>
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
#include "core/rate_ratio.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

constexpr CurrencyCode kRub("RUB");
constexpr CurrencyCode kKzt("KZT");
constexpr CurrencyCode kJpy("JPY");
constexpr CurrencyCode kGbp("GBP");

// The published feeds of 2026-12-04 (ECB) and 2026-12-05 (CBR), and a manual
// rate, as ADR-0020 stores them. The expected results below were computed
// with Python's unlimited integers, following the same steps: 6 extra digits
// per step, rounded half away from zero, rounded once to minor units.
class ConversionServiceTest : public ::testing::Test {
 protected:
  ConversionServiceTest() {
    for (const auto& [code, digits] : {
             std::pair{kEur, 2},
             std::pair{kUsd, 2},
             std::pair{kRub, 2},
             std::pair{kKzt, 2},
             std::pair{kJpy, 0},
             std::pair{kGbp, 2},
         }) {
      currencies_.Add(Currency::Create(code, digits).value()).value();
    }
    // ECB: 1 EUR = 1.0801 USD, 1 EUR = 173.95 JPY.
    Put(kUsd, kEur, Date(2026, 12, 4), RateBase::kQuote, 1, 108'010'000,
        RateOrigin::kEcb);
    Put(kJpy, kEur, Date(2026, 12, 4), RateBase::kQuote, 1, 17'395'000'000,
        RateOrigin::kEcb);
    // CBR: 1 EUR = 90.2736 RUB (RUB's link to EUR), 100 KZT = 18.2363 RUB.
    Put(kRub, kEur, Date(2026, 12, 5), RateBase::kQuote, 1, 9'027'360'000,
        RateOrigin::kCbr);
    Put(kKzt, kRub, Date(2026, 12, 5), RateBase::kCurrency, 100, 1'823'630'000,
        RateOrigin::kCbr);
    // Manual: 1 GBP = 1.27 USD.
    Put(kGbp, kUsd, Date(2026, 12, 1), RateBase::kCurrency, 1, 127'000'000,
        RateOrigin::kManual);
  }

  void Put(CurrencyCode currency, CurrencyCode quote,
           std::chrono::year_month_day date, RateBase base, std::int64_t units,
           std::int64_t value, RateOrigin origin) {
    rates_
        .Put(ExchangeRate::Create({
                                      .currency = currency,
                                      .quote = quote,
                                      .date = date,
                                      .base = base,
                                      .units = units,
                                      .value = value,
                                      .origin = origin,
                                  })
                 .value())
        .value();
  }

  Result<Money> Convert(Money amount, CurrencyCode target,
                        std::chrono::year_month_day on = kToday) {
    return service_.Convert(amount, target, on);
  }

  static constexpr std::chrono::year_month_day kToday{
      std::chrono::year{2026}, std::chrono::month{12}, std::chrono::day{7}};

  InMemoryCurrencyRepository currencies_;
  InMemoryExchangeRateRepository rates_{&currencies_};
  ConversionService service_{&currencies_, &rates_};
};

TEST_F(ConversionServiceTest, SameCurrencyNeedsNoRate) {
  EXPECT_EQ(Convert(Money(12'345, kGbp), kGbp), Money(12'345, kGbp));
}

TEST_F(ConversionServiceTest, ConvertsInBothDirectionsOfOneRate) {
  EXPECT_EQ(Convert(Usd(10'000), kEur), Eur(9'258));   // 100 USD = 92.58 EUR
  EXPECT_EQ(Convert(Eur(10'000), kUsd), Usd(10'801));  // 100 EUR = 108.01 USD
  EXPECT_EQ(Convert(Money(1'234'567, kKzt), kRub),     // per 100 units
            Money(225'139, kRub));
}

TEST_F(ConversionServiceTest, FollowsChainsUpAndDown) {
  // KZT -> RUB -> EUR, and on down to USD.
  EXPECT_EQ(Convert(Money(1'234'567, kKzt), kEur), Eur(2'494));
  EXPECT_EQ(Convert(Money(1'234'567, kKzt), kUsd), Usd(2'694));
  EXPECT_EQ(Convert(Money(-1'234'567, kKzt), kUsd), Usd(-2'694));
  // RUB -> EUR -> USD: the ECB x CBR cross rate (ADR-0020).
  EXPECT_EQ(Convert(Money(1'000'000, kRub), kUsd), Usd(11'965));
  // A manual rate joins the chains like any other: GBP -> USD -> EUR.
  EXPECT_EQ(Convert(Money(10'000, kGbp), kEur), Eur(11'758));
}

TEST_F(ConversionServiceTest, MeetsAtTheFirstSharedCurrency) {
  // GBP and USD meet at USD: one step, no detour through EUR. With no USD
  // rate at all, GBP -> USD still works.
  InMemoryCurrencyRepository currencies;
  currencies.Add(Currency::Create(kGbp, 2).value()).value();
  currencies.Add(Currency::Create(kUsd, 2).value()).value();
  InMemoryExchangeRateRepository rates{&currencies};
  rates
      .Put(ExchangeRate::Create({
                                    .currency = kGbp,
                                    .quote = kUsd,
                                    .date = Date(2026, 12, 1),
                                    .value = 127'000'000,
                                })
               .value())
      .value();
  ConversionService service(&currencies, &rates);

  EXPECT_EQ(service.Convert(Money(10'000, kGbp), kUsd, kToday), Usd(12'700));
  EXPECT_EQ(service.Convert(Usd(12'700), kGbp, kToday), Money(10'000, kGbp));
}

TEST_F(ConversionServiceTest, HandlesDifferentMinorDigits) {
  EXPECT_EQ(Convert(Money(1'000, kJpy), kEur), Eur(575));    // 1000 JPY
  EXPECT_EQ(Convert(Eur(1'000), kJpy), Money(1'740, kJpy));  // 1739.5 JPY
  EXPECT_EQ(Convert(Money(1, kJpy), kEur), Eur(1));          // 0.00575 EUR
}

TEST_F(ConversionServiceTest, UsesTheLatestRateOnOrBeforeTheDate) {
  // A newer USD rate: 1 EUR = 1.1000 USD from 2026-12-06.
  Put(kUsd, kEur, Date(2026, 12, 6), RateBase::kQuote, 1, 110'000'000,
      RateOrigin::kEcb);

  EXPECT_EQ(Convert(Eur(10'000), kUsd, Date(2026, 12, 5)), Usd(10'801));
  EXPECT_EQ(Convert(Eur(10'000), kUsd, Date(2026, 12, 6)), Usd(11'000));
  EXPECT_EQ(Convert(Eur(10'000), kUsd, kToday), Usd(11'000));
  // Before the first USD rate there is none.
  EXPECT_EQ(Convert(Eur(10'000), kUsd, Date(2026, 12, 3)).error().code,
            ErrorCode::kNotFound);
}

TEST_F(ConversionServiceTest, ARateFromAnotherSourceChangesTheChain) {
  // 100 USD in RUB through EUR (ECB x CBR) ...
  EXPECT_EQ(Convert(Usd(10'000), kRub), Money(835'789, kRub));

  // ... and directly once USD's source is the CBR: 1 USD = 83.3782 RUB.
  Put(kUsd, kRub, Date(2026, 12, 6), RateBase::kCurrency, 1, 8'337'820'000,
      RateOrigin::kCbr);
  EXPECT_EQ(Convert(Usd(10'000), kRub), Money(833'782, kRub));
  // Earlier dates still use the ECB chain.
  EXPECT_EQ(Convert(Usd(10'000), kRub, Date(2026, 12, 5)),
            Money(835'789, kRub));
}

TEST_F(ConversionServiceTest, NoRateIsNotFound) {
  constexpr CurrencyCode kChf("CHF");
  currencies_.Add(Currency::Create(kChf, 2).value()).value();

  const Result<Money> converted = Convert(Money(100, kChf), kEur);

  ASSERT_FALSE(converted.has_value());
  EXPECT_EQ(converted.error().code, ErrorCode::kNotFound);
  EXPECT_EQ(converted.error().message,
            "no exchange rate from CHF to EUR on 2026-12-07");
}

TEST_F(ConversionServiceTest, ATooLargeResultIsAnError) {
  const Result<Money> converted =
      Convert(Eur(std::numeric_limits<std::int64_t>::max() / 2), kUsd);

  ASSERT_FALSE(converted.has_value());
  EXPECT_EQ(converted.error().code, ErrorCode::kRuleViolation);
}

TEST_F(ConversionServiceTest, ACycleInTheRatesIsAnErrorNotALoop) {
  // Broken data: EUR quoted against USD while USD is quoted against EUR.
  Put(kEur, kUsd, Date(2026, 12, 6), RateBase::kCurrency, 1, 92'580'000,
      RateOrigin::kManual);

  const Result<Money> converted = Convert(Usd(10'000), kRub);

  ASSERT_FALSE(converted.has_value());
  EXPECT_EQ(converted.error().code, ErrorCode::kRuleViolation);
  EXPECT_NE(converted.error().message.find("cycle"), std::string::npos);
}

TEST_F(ConversionServiceTest, SumsConvertedAmounts) {
  const std::vector<Money> totals{
      Eur(10'000),
      Usd(10'000),
      Money(1'234'567, kKzt),
  };

  EXPECT_EQ(
      service_.ConvertSum(totals, kEur, kToday),
      (ConvertedSum{.total = Eur(10'000 + 9'258 + 2'494), .unconverted = {}}));
}

TEST_F(ConversionServiceTest, ASumWithoutARateIsIncompleteNotZero) {
  constexpr CurrencyCode kChf("CHF");
  currencies_.Add(Currency::Create(kChf, 2).value()).value();
  const std::vector<Money> totals{Eur(10'000), Money(5'000, kChf), Usd(10'000)};

  EXPECT_EQ(service_.ConvertSum(totals, kEur, kToday),
            (ConvertedSum{.total = Eur(10'000 + 9'258),
                          .unconverted = {Money(5'000, kChf)}}));
}

TEST_F(ConversionServiceTest, OtherErrorsFailTheWholeSum) {
  const std::vector<Money> totals{
      Eur(10'000),
      Eur(std::numeric_limits<std::int64_t>::max() / 2),
  };

  EXPECT_EQ(service_.ConvertSum(totals, kUsd, kToday).error().code,
            ErrorCode::kRuleViolation);
}

TEST_F(ConversionServiceTest, MarketRateFollowsTheChains) {
  constexpr std::int64_t kScale = 10'000'000'000;  // 10 decimals
  // 1 EUR = 90.2736 RUB: one stored rate.
  EXPECT_EQ(service_.MarketRate(kEur, kRub, kToday),
            (RateRatio{.numerator = 902'736'000'000, .denominator = kScale}));
  // USD -> EUR -> RUB, each step rounded to 10 decimals: 83.5789278787.
  EXPECT_EQ(service_.MarketRate(kUsd, kRub, kToday),
            (RateRatio{.numerator = 835'789'278'787, .denominator = kScale}));
  // GBP -> USD -> EUR (a manual rate in the chain): 1.175817054.
  EXPECT_EQ(service_.MarketRate(kGbp, kEur, kToday),
            (RateRatio{.numerator = 11'758'170'540, .denominator = kScale}));
}

TEST_F(ConversionServiceTest, MarketRateBelowOneIsWorkedOutTheOtherWay) {
  constexpr std::int64_t kScale = 10'000'000'000;
  // 1 USD = 1 / 1.0801 EUR.
  EXPECT_EQ(service_.MarketRate(kUsd, kEur, kToday),
            (RateRatio{.numerator = kScale, .denominator = 10'801'000'000}));
  // 1 KZT = 1 / 495.0214681706 EUR: EUR -> RUB -> KZT keeps more digits than
  // KZT -> RUB -> EUR (0.0020201144).
  EXPECT_EQ(service_.MarketRate(kKzt, kEur, kToday),
            (RateRatio{.numerator = kScale, .denominator = 4'950'214'681'706}));
}

TEST_F(ConversionServiceTest, MarketRateOfACurrencyToItselfIsOne) {
  EXPECT_EQ(service_.MarketRate(kRub, kRub, kToday),
            (RateRatio{.numerator = 1, .denominator = 1}));
}

TEST_F(ConversionServiceTest, MarketRateNeedsAChainOfRates) {
  constexpr CurrencyCode kChf("CHF");
  currencies_.Add(Currency::Create(kChf, 2).value()).value();
  EXPECT_EQ(service_.MarketRate(kChf, kEur, kToday).error().code,
            ErrorCode::kNotFound);
  // Before the first CBR rate there is no RUB rate.
  EXPECT_EQ(service_.MarketRate(kEur, kRub, Date(2026, 12, 4)).error().code,
            ErrorCode::kNotFound);
}

}  // namespace
}  // namespace mymoney::core::test

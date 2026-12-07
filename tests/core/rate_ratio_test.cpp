#include "core/rate_ratio.h"

#include <cstdint>
#include <optional>

#include <gtest/gtest.h>

#include "core/test_util.h"

namespace mymoney::core {
namespace {

constexpr std::int64_t kScale = 100'000'000;  // a typed rate's 8 decimals

constexpr RateRatio Ratio(std::int64_t numerator, std::int64_t denominator) {
  return {.numerator = numerator, .denominator = denominator};
}

TEST(RateRatioTest, InvertsAndComparesWithOne) {
  EXPECT_EQ(Inverse(Ratio(2, 3)), Ratio(3, 2));
  EXPECT_TRUE(IsAtLeastOne(Ratio(3, 2)));
  EXPECT_TRUE(IsAtLeastOne(Ratio(5, 5)));
  EXPECT_FALSE(IsAtLeastOne(Ratio(2, 3)));
}

TEST(RateRatioTest, ParsesTypedRates) {
  EXPECT_EQ(ParseRateRatio("90.2736"), Ratio(9'027'360'000, kScale));
  EXPECT_EQ(ParseRateRatio("90,2736"), Ratio(9'027'360'000, kScale));
  EXPECT_EQ(ParseRateRatio("2"), Ratio(200'000'000, kScale));
  EXPECT_EQ(ParseRateRatio("0.00000001"), Ratio(1, kScale));
}

TEST(RateRatioTest, RefusesZeroAndMalformedRates) {
  for (const char* text :
       {"", "0", "0.0", "-1", "1.123456789", "1.", "abc", "1 000", "1e5"}) {
    EXPECT_EQ(ParseRateRatio(text), std::nullopt) << text;
  }
}

TEST(RateRatioTest, RoundsToSignificantDigits) {
  // 90.27364 -> 90.2736; 1 / 90.2736 = 0.01107743... -> 0.0110774.
  EXPECT_EQ(RoundToSignificantDigits(Ratio(9'027'364, 100'000), 6),
            Ratio(902'736, 10'000));
  EXPECT_EQ(RoundToSignificantDigits(Ratio(10'000, 902'736), 6),
            Ratio(110'774, 10'000'000));
  // Half away from zero: 2/3 -> 0.666667.
  EXPECT_EQ(RoundToSignificantDigits(Ratio(2, 3), 6),
            Ratio(666'667, 1'000'000));
  // Never less than whole units: 1234567.89 keeps 7 digits.
  EXPECT_EQ(RoundToSignificantDigits(Ratio(123'456'789, 100), 6),
            Ratio(1'234'568, 1));
}

TEST(RateRatioTest, RoundsToAtMostEightDecimals) {
  // 0.0000123456789 has its first digit in the 5th decimal: only 4 digits fit.
  EXPECT_EQ(RoundToSignificantDigits(Ratio(123'456'789, 10'000'000'000'000), 6),
            Ratio(1'235, kScale));
  // Below 0.000000005 nothing is left.
  EXPECT_EQ(RoundToSignificantDigits(Ratio(1, 1'000'000'000), 6), std::nullopt);
}

TEST(RateRatioTest, FormatsWithoutTrailingZeros) {
  EXPECT_EQ(FormatRateRatio(Ratio(9'027'360'000, kScale), 6), "90.2736");
  EXPECT_EQ(FormatRateRatio(Ratio(kScale, 9'027'360'000), 6), "0.0110774");
  EXPECT_EQ(FormatRateRatio(Ratio(17'395, 100), 6), "173.95");
  EXPECT_EQ(FormatRateRatio(Ratio(3, 1), 6), "3");
  EXPECT_EQ(FormatRateRatio(Ratio(1, 2), 6), "0.5");
  // 9.999996 rounds up to the next power of ten.
  EXPECT_EQ(FormatRateRatio(Ratio(9'999'996, 1'000'000), 6), "10");
  EXPECT_EQ(FormatRateRatio(Ratio(123'456'789, 100), 6), "1234568");
  EXPECT_EQ(FormatRateRatio(Ratio(1, 1'000'000'000), 6), "0");
}

TEST(RateRatioTest, AppliesARateToAnAmount) {
  // 100.00 USD at 90.2736 = 9027.36 RUB.
  EXPECT_EQ(ApplyRate(10'000, Ratio(9'027'360'000, kScale), 2, 2), 902'736);
  // 1000 JPY (no decimals) at 1 / 173.95 = 5.7488... -> 5.75 EUR, and back.
  EXPECT_EQ(ApplyRate(1'000, Ratio(100, 17'395), 0, 2), 575);
  EXPECT_EQ(ApplyRate(575, Ratio(17'395, 100), 2, 0), 1'000);
  // Half away from zero: 0.01 at 0.5 is 0.005 -> 0.01.
  EXPECT_EQ(ApplyRate(1, Ratio(1, 2), 2, 2), 1);
  EXPECT_EQ(ApplyRate(-1, Ratio(1, 2), 2, 2), -1);
}

TEST(RateRatioTest, ApplyRateReportsOverflow) {
  constexpr std::int64_t kHuge = 4'000'000'000'000'000'000;
  EXPECT_EQ(ApplyRate(kHuge, Ratio(3, 1), 2, 2), std::nullopt);
  EXPECT_EQ(ApplyRate(1, Ratio(kHuge, 1), 0, 4), std::nullopt);
}

TEST(RateRatioTest, FindsTheRateBetweenTwoAmounts) {
  EXPECT_EQ(RateBetween(10'000, 2, 902'736, 2), Ratio(902'736, 10'000));
  // 1000 JPY -> 5.75 EUR: 5.75 / 1000.
  EXPECT_EQ(RateBetween(1'000, 0, 575, 2), Ratio(575, 100'000));
  EXPECT_EQ(RateBetween(575, 2, 1'000, 0), Ratio(100'000, 575));
}

}  // namespace
}  // namespace mymoney::core

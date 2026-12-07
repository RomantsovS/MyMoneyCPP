#include "core/exact_math.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <random>

#include <gtest/gtest.h>

namespace mymoney::core {
namespace {

constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t kRateScale = 100'000'000;  // rates are stored * 10^8
constexpr std::int64_t kTwoTo31 = 2'147'483'648;
constexpr std::int64_t kTwoTo32 = 4'294'967'296;

TEST(ExactMathTest, MultipliesAndDividesExactly) {
  EXPECT_EQ(MultiplyDivideRounded(1250, 3, 2), 1875);
  EXPECT_EQ(MultiplyDivideRounded(0, 7, 3), 0);
  EXPECT_EQ(MultiplyDivideRounded(7, 0, 3), 0);
  EXPECT_EQ(MultiplyDivideRounded(-1250, 3, 2), -1875);
  EXPECT_EQ(MultiplyDivideRounded(1250, -3, 2), -1875);
  EXPECT_EQ(MultiplyDivideRounded(-1250, -3, 2), 1875);
}

TEST(ExactMathTest, RoundsHalfAwayFromZero) {
  EXPECT_EQ(MultiplyDivideRounded(5, 1, 2), 3);    // 2.5
  EXPECT_EQ(MultiplyDivideRounded(-5, 1, 2), -3);  // -2.5
  EXPECT_EQ(MultiplyDivideRounded(7, 1, 3), 2);    // 2.33
  EXPECT_EQ(MultiplyDivideRounded(8, 1, 3), 3);    // 2.67
  EXPECT_EQ(MultiplyDivideRounded(-8, 1, 3), -3);  // -2.67
  EXPECT_EQ(MultiplyDivideRounded(1, 1, 4), 0);    // 0.25
  EXPECT_EQ(MultiplyDivideRounded(-1, 1, 4), 0);   // -0.25
}

// The cases currency conversion needs (ADR-0020): a rate is an integer scaled
// by 10^8 for a number of units of the currency.
TEST(ExactMathTest, ConvertsWithPublishedRates) {
  // CBR: 100 KZT = 18.2363 RUB, so 12 345.67 KZT = 2 251.39 RUB.
  EXPECT_EQ(MultiplyDivideRounded(1'234'567, 1'823'630'000, 100 * kRateScale),
            225'139);
  // ECB: 1 EUR = 1.0801 USD, so 100.00 USD = 92.58 EUR (the inverse
  // direction divides by the rate).
  EXPECT_EQ(MultiplyDivideRounded(10'000, kRateScale, 108'010'000), 9'258);
}

TEST(ExactMathTest, ProductMayExceedInt64WhenTheResultFits) {
  // 10^15 * 10^8 = 10^23 does not fit into int64; the result does.
  constexpr std::int64_t kBig = 1'000'000'000'000'000;
  EXPECT_EQ(MultiplyDivideRounded(kBig, kRateScale, kRateScale), kBig);
  EXPECT_EQ(MultiplyDivideRounded(kBig, (3 * kRateScale) + 1, kRateScale),
            3'000'000'010'000'000);
  EXPECT_EQ(MultiplyDivideRounded(kMax, kMax, kMax), kMax);
  EXPECT_EQ(MultiplyDivideRounded(kMin, kMax, kMax), kMin);
}

TEST(ExactMathTest, ReachesBothEndsOfInt64) {
  EXPECT_EQ(MultiplyDivideRounded(kMax, 1, 1), kMax);
  EXPECT_EQ(MultiplyDivideRounded(kMin, 1, 1), kMin);
  // (2^32 + 1) * (2^32 - 1) / 2 = 2^63 - 0.5, which rounds to -2^63 when
  // negative: exactly INT64_MIN.
  EXPECT_EQ(MultiplyDivideRounded(-(kTwoTo32 + 1), kTwoTo32 - 1, 2), kMin);
}

TEST(ExactMathTest, ReportsResultsThatDoNotFit) {
  EXPECT_EQ(MultiplyDivideRounded(kMax, 2, 1), std::nullopt);
  EXPECT_EQ(MultiplyDivideRounded(kMax, kMax, 1), std::nullopt);
  EXPECT_EQ(MultiplyDivideRounded(kMin, -1, 1), std::nullopt);  // 2^63
  // 2^63 - 0.5 rounds up to 2^63, one more than INT64_MAX.
  EXPECT_EQ(MultiplyDivideRounded(kTwoTo32 + 1, kTwoTo32 - 1, 2), std::nullopt);
}

// Where the product fits into int64, the result must equal plain int64
// arithmetic. Random inputs below 2^31 keep the product below 2^62.
TEST(ExactMathTest, AgreesWithInt64ArithmeticOnRandomInputs) {
  // A fixed seed on purpose: every run checks the same inputs, so a failure
  // can be reproduced.
  // NOLINTNEXTLINE(bugprone-random-generator-seed)
  std::mt19937_64 random(20261207);
  std::uniform_int_distribution<std::int64_t> factor(-kTwoTo31, kTwoTo31);
  std::uniform_int_distribution<std::int64_t> divisor(1, kTwoTo31);
  for (int i = 0; i < 100'000; ++i) {
    const std::int64_t value = factor(random);
    const std::int64_t numerator = factor(random);
    const std::int64_t denominator = divisor(random);

    const std::int64_t product = value * numerator;
    std::int64_t expected = product / denominator;  // truncates toward zero
    const std::int64_t remainder = product % denominator;
    if (2 * (remainder < 0 ? -remainder : remainder) >= denominator) {
      expected += product < 0 ? -1 : 1;
    }
    ASSERT_EQ(MultiplyDivideRounded(value, numerator, denominator), expected)
        << value << " * " << numerator << " / " << denominator;
  }
}

TEST(ExactMathDeathTest, NonPositiveDenominatorStopsTheProgram) {
  EXPECT_DEATH((void)MultiplyDivideRounded(1, 1, 0), "positive denominator");
  EXPECT_DEATH((void)MultiplyDivideRounded(1, 1, -2), "positive denominator");
}

}  // namespace
}  // namespace mymoney::core

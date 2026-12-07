#include "core/transfer_amounts.h"

#include <cstdint>
#include <optional>

#include <gtest/gtest.h>

#include "core/rate_ratio.h"
#include "core/test_util.h"

namespace mymoney::core {
namespace {

constexpr TransferField kOut = TransferField::kAmountOut;
constexpr TransferField kIn = TransferField::kAmountIn;
constexpr TransferField kRate = TransferField::kRate;

// 1 EUR = 90.2736 RUB, as a market rate from RUB to EUR (below 1).
constexpr RateRatio kRubToEur{.numerator = 10'000, .denominator = 902'736};

// USD (2 decimals) to RUB (2 decimals) unless a test says otherwise.
class TransferAmountsTest : public ::testing::Test {
 protected:
  TransferAmounts amounts_{2, 2};
};

TEST_F(TransferAmountsTest, StartsEmpty) {
  EXPECT_EQ(amounts_.Text(kOut), "");
  EXPECT_EQ(amounts_.Text(kIn), "");
  EXPECT_EQ(amounts_.Text(kRate), "");
  EXPECT_FALSE(amounts_.IsCalculated(kOut));
  EXPECT_FALSE(amounts_.IsCalculated(kIn));
  EXPECT_FALSE(amounts_.IsCalculated(kRate));
  EXPECT_FALSE(amounts_.IsMarketRate());
  EXPECT_FALSE(amounts_.rate_inverted());
  EXPECT_EQ(amounts_.amount_out(), std::nullopt);
  EXPECT_EQ(amounts_.amount_in(), std::nullopt);
}

TEST_F(TransferAmountsTest, CalculatesTheRateFromTwoAmounts) {
  amounts_.Edit(kOut, "100");
  amounts_.Edit(kIn, "9027.36");

  EXPECT_EQ(amounts_.Text(kRate), "90.2736");
  EXPECT_TRUE(amounts_.IsCalculated(kRate));
  // Typed texts stay as typed.
  EXPECT_EQ(amounts_.Text(kOut), "100");
  EXPECT_EQ(amounts_.amount_out(), 10'000);
  EXPECT_EQ(amounts_.amount_in(), 902'736);
}

TEST_F(TransferAmountsTest, CalculatesAnAmountFromTheOtherAndTheRate) {
  amounts_.Edit(kOut, "100");
  amounts_.Edit(kRate, "90");
  EXPECT_EQ(amounts_.Text(kIn), "9000.00");
  EXPECT_TRUE(amounts_.IsCalculated(kIn));

  // Now the rate and the amount received are the last two edited.
  amounts_.Edit(kIn, "4500");
  EXPECT_EQ(amounts_.Text(kOut), "50.00");
  EXPECT_TRUE(amounts_.IsCalculated(kOut));
  EXPECT_EQ(amounts_.amount_out(), 5'000);
  EXPECT_EQ(amounts_.amount_in(), 450'000);
}

TEST_F(TransferAmountsTest, KeepsTheTwoLastEditedFields) {
  amounts_.Edit(kOut, "100");
  amounts_.Edit(kIn, "9000");
  // A rate typed now replaces the older amount, not the newer one.
  amounts_.Edit(kRate, "80");
  EXPECT_EQ(amounts_.Text(kOut), "112.50");
  EXPECT_EQ(amounts_.Text(kIn), "9000");
  EXPECT_TRUE(amounts_.IsCalculated(kOut));

  // Editing the calculated field makes it a kept one again.
  amounts_.Edit(kOut, "200");
  EXPECT_EQ(amounts_.Text(kIn), "16000.00");
  EXPECT_TRUE(amounts_.IsCalculated(kIn));
}

TEST_F(TransferAmountsTest, StartsFromTheMarketRateAsShown) {
  // 90.27364 is shown, and used, as 90.2736.
  amounts_.SetMarketRate(
      RateRatio{.numerator = 9'027'364, .denominator = 100'000});
  EXPECT_EQ(amounts_.Text(kRate), "90.2736");
  EXPECT_TRUE(amounts_.IsMarketRate());
  EXPECT_FALSE(amounts_.IsCalculated(kRate));

  amounts_.Edit(kOut, "1000");
  EXPECT_EQ(amounts_.Text(kIn), "90273.60");
  EXPECT_TRUE(amounts_.IsCalculated(kIn));
  EXPECT_TRUE(amounts_.IsMarketRate());
}

TEST_F(TransferAmountsTest, TwoTypedAmountsReplaceTheMarketRate) {
  amounts_.SetMarketRate(RateRatio{.numerator = 90, .denominator = 1});
  amounts_.Edit(kOut, "100");
  amounts_.Edit(kIn, "9100");

  EXPECT_FALSE(amounts_.IsMarketRate());
  EXPECT_TRUE(amounts_.IsCalculated(kRate));
  EXPECT_EQ(amounts_.Text(kRate), "91");

  // Emptying one of them brings the market rate back.
  amounts_.Edit(kIn, "");
  EXPECT_TRUE(amounts_.IsMarketRate());
  EXPECT_EQ(amounts_.Text(kRate), "90");
  EXPECT_EQ(amounts_.Text(kIn), "9000.00");
}

TEST_F(TransferAmountsTest, ATypedRateWinsOverTheMarketRate) {
  amounts_.SetMarketRate(RateRatio{.numerator = 90, .denominator = 1});
  amounts_.Edit(kRate, "88");
  amounts_.Edit(kOut, "10");
  EXPECT_EQ(amounts_.Text(kIn), "880.00");

  // A new market rate (another date) does not replace it.
  amounts_.SetMarketRate(RateRatio{.numerator = 95, .denominator = 1});
  EXPECT_EQ(amounts_.Text(kRate), "88");
  EXPECT_EQ(amounts_.Text(kIn), "880.00");
  EXPECT_FALSE(amounts_.IsMarketRate());
}

TEST_F(TransferAmountsTest, FollowsANewMarketRateUntilARateIsTyped) {
  amounts_.SetMarketRate(RateRatio{.numerator = 90, .denominator = 1});
  amounts_.Edit(kOut, "10");
  amounts_.SetMarketRate(RateRatio{.numerator = 95, .denominator = 1});
  EXPECT_EQ(amounts_.Text(kIn), "950.00");

  amounts_.SetMarketRate(std::nullopt);
  EXPECT_EQ(amounts_.Text(kRate), "");
  EXPECT_EQ(amounts_.Text(kIn), "");
  EXPECT_EQ(amounts_.amount_in(), std::nullopt);
}

TEST_F(TransferAmountsTest, ReadsTheRateInItsDirectionOfAtLeastOne) {
  // RUB to EUR: 1 EUR = 90.2736 RUB, not 1 RUB = 0.0110774 EUR.
  amounts_.SetMarketRate(kRubToEur);
  EXPECT_TRUE(amounts_.rate_inverted());
  EXPECT_EQ(amounts_.Text(kRate), "90.2736");

  amounts_.Edit(kOut, "9027.36");
  EXPECT_EQ(amounts_.Text(kIn), "100.00");
}

TEST_F(TransferAmountsTest, ACalculatedRateAlsoReadsAtLeastOne) {
  amounts_.Edit(kOut, "100");
  amounts_.Edit(kIn, "50");
  EXPECT_TRUE(amounts_.rate_inverted());
  EXPECT_EQ(amounts_.Text(kRate), "2");

  amounts_.Edit(kIn, "300");
  EXPECT_FALSE(amounts_.rate_inverted());
  EXPECT_EQ(amounts_.Text(kRate), "3");
}

TEST_F(TransferAmountsTest, FlipKeepsTheAmounts) {
  amounts_.SetMarketRate(kRubToEur);
  amounts_.Edit(kOut, "9027.36");
  amounts_.Flip();

  EXPECT_FALSE(amounts_.rate_inverted());
  EXPECT_EQ(amounts_.Text(kRate), "0.0110774");
  EXPECT_EQ(amounts_.Text(kIn), "100.00");

  // The direction stays as chosen when the amounts change.
  amounts_.Edit(kIn, "200");
  EXPECT_FALSE(amounts_.rate_inverted());
}

TEST_F(TransferAmountsTest, FlipKeepsATypedRateExact) {
  amounts_.Edit(kRate, "90");
  amounts_.Edit(kOut, "100");
  amounts_.Flip();

  EXPECT_TRUE(amounts_.rate_inverted());
  EXPECT_EQ(amounts_.Text(kRate), "0.0111111");
  amounts_.Edit(kOut, "1000");
  EXPECT_EQ(amounts_.Text(kIn), "90000.00");  // 90, not 1 / 0.0111111
}

TEST_F(TransferAmountsTest, ARateIsTypedInTheDirectionShown) {
  // Flipped before typing: 1 <in currency> = 90 <out currency>.
  amounts_.Flip();
  amounts_.Edit(kRate, "90");
  amounts_.Edit(kOut, "9000");
  EXPECT_EQ(amounts_.Text(kIn), "100.00");

  // The typed rate is now the oldest field and is calculated, but the
  // direction stays: 9000 -> 18000 is a rate of 2, shown as 0.5.
  amounts_.Edit(kIn, "18000");
  EXPECT_TRUE(amounts_.IsCalculated(kRate));
  EXPECT_TRUE(amounts_.rate_inverted());
  EXPECT_EQ(amounts_.Text(kRate), "0.5");
  EXPECT_EQ(amounts_.Text(kOut), "9000");
}

TEST_F(TransferAmountsTest, HandlesDifferentDecimalPlaces) {
  // JPY (no decimals) to EUR: 1 EUR = 173.95 JPY.
  TransferAmounts amounts(0, 2);
  amounts.SetMarketRate(RateRatio{.numerator = 100, .denominator = 17'395});
  EXPECT_EQ(amounts.Text(kRate), "173.95");

  amounts.Edit(kOut, "1000");
  EXPECT_EQ(amounts.Text(kIn), "5.75");
  amounts.Edit(kIn, "10");
  amounts.Edit(kRate, "170");
  EXPECT_EQ(amounts.Text(kOut), "1700");
  // A JPY amount has no decimals.
  amounts.Edit(kOut, "1700.5");
  EXPECT_EQ(amounts.amount_out(), std::nullopt);
}

TEST_F(TransferAmountsTest, RoundsHalfAwayFromZero) {
  amounts_.Edit(kRate, "0.5");
  amounts_.Edit(kOut, "0.01");
  EXPECT_EQ(amounts_.Text(kIn), "0.01");
  amounts_.Edit(kOut, "0.03");
  EXPECT_EQ(amounts_.Text(kIn), "0.02");
}

TEST_F(TransferAmountsTest, InvalidInputCalculatesNothing) {
  amounts_.SetMarketRate(RateRatio{.numerator = 90, .denominator = 1});
  amounts_.Edit(kOut, "abc");
  EXPECT_EQ(amounts_.Text(kIn), "");
  EXPECT_EQ(amounts_.amount_out(), std::nullopt);

  amounts_.Edit(kOut, "10");
  amounts_.Edit(kRate, "0");
  EXPECT_EQ(amounts_.Text(kIn), "");
  EXPECT_EQ(amounts_.amount_in(), std::nullopt);

  // An amount that rounds to zero cannot be saved.
  amounts_.Edit(kRate, "0.0001");
  amounts_.Edit(kOut, "0.01");
  EXPECT_EQ(amounts_.Text(kIn), "");
  EXPECT_EQ(amounts_.amount_in(), std::nullopt);
}

TEST_F(TransferAmountsTest, LoadsAStoredTransfer) {
  amounts_.Load(10'000, 902'736);
  EXPECT_EQ(amounts_.Text(kOut), "100.00");
  EXPECT_EQ(amounts_.Text(kIn), "9027.36");
  EXPECT_EQ(amounts_.Text(kRate), "90.2736");
  EXPECT_TRUE(amounts_.IsCalculated(kRate));

  // The market rate of its date does not change a stored transfer.
  amounts_.SetMarketRate(RateRatio{.numerator = 95, .denominator = 1});
  EXPECT_EQ(amounts_.Text(kRate), "90.2736");
  EXPECT_EQ(amounts_.amount_in(), 902'736);

  // Typing a rate keeps the amount received and recalculates the other.
  amounts_.Edit(kRate, "90");
  EXPECT_EQ(amounts_.Text(kOut), "100.30");
}

}  // namespace
}  // namespace mymoney::core

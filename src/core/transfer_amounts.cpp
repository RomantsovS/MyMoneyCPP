#include "core/transfer_amounts.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/amount_text.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/error.h"
#include "core/money.h"
#include "core/rate_ratio.h"

namespace mymoney::core {
namespace {

constexpr std::size_t Index(TransferField field) {
  return static_cast<std::size_t>(field);
}

// A calculated amount that a user could have typed.
std::optional<std::int64_t> Enterable(std::optional<std::int64_t> amount) {
  if (amount.has_value() &&
      (*amount <= 0 || *amount > Money::kMaxInputMinorUnits)) {
    return std::nullopt;
  }
  return amount;
}

}  // namespace

TransferAmounts::TransferAmounts(int out_digits, int in_digits)
    : out_digits_(out_digits), in_digits_(in_digits) {
  Check(out_digits >= 0 && out_digits <= Currency::kMaxMinorDigits &&
            in_digits >= 0 && in_digits <= Currency::kMaxMinorDigits,
        "TransferAmounts needs 0..kMaxMinorDigits decimals");
}

void TransferAmounts::Load(std::int64_t amount_out, std::int64_t amount_in) {
  texts_.at(Index(TransferField::kAmountOut)) =
      FormatAmount(amount_out, out_digits_);
  texts_.at(Index(TransferField::kAmountIn)) =
      FormatAmount(amount_in, in_digits_);
  texts_.at(Index(TransferField::kRate)).clear();
  typed_ = {TransferField::kAmountOut, TransferField::kAmountIn};
  typed_rate_.reset();
  rate_inverted_ = false;
  direction_fixed_ = false;
  Update();
}

void TransferAmounts::SetMarketRate(std::optional<RateRatio> rate) {
  market_rate_.reset();
  if (rate.has_value()) {
    // Rounded in the direction it is shown in by default.
    const bool at_least_one = IsAtLeastOne(*rate);
    const std::optional<RateRatio> rounded = RoundToSignificantDigits(
        at_least_one ? *rate : Inverse(*rate), kRateSignificantDigits);
    market_rate_ = at_least_one ? rounded : rounded.transform(Inverse);
  }
  Update();
}

void TransferAmounts::Edit(TransferField field, std::string_view text) {
  std::erase(typed_, field);
  texts_.at(Index(field)) = text;
  if (field == TransferField::kRate) {
    typed_rate_.reset();
    if (!text.empty()) {
      direction_fixed_ = true;
      const std::optional<RateRatio> parsed = ParseRateRatio(text);
      typed_rate_ = rate_inverted_ ? parsed.transform(Inverse) : parsed;
    }
  }
  if (!text.empty()) {
    typed_.push_back(field);
    if (typed_.size() > 2) {
      typed_.erase(typed_.begin());
    }
  }
  Update();
}

void TransferAmounts::Flip() {
  rate_inverted_ = !rate_inverted_;
  direction_fixed_ = true;
  if (IsTyped(TransferField::kRate) && typed_rate_.has_value()) {
    texts_.at(Index(TransferField::kRate)) = RateText(*typed_rate_);
  }
  Update();
}

std::string TransferAmounts::Text(TransferField field) const {
  return texts_.at(Index(field));
}

std::string TransferAmounts::RateText(RateRatio rate) const {
  return FormatRateRatio(rate_inverted_ ? Inverse(rate) : rate,
                         kRateSignificantDigits);
}

std::optional<std::int64_t> TransferAmounts::ParseField(TransferField field,
                                                        int digits) const {
  const Result<std::int64_t> amount =
      ParseAmount(texts_.at(Index(field)), digits);
  if (!amount.has_value() || *amount <= 0) {
    return std::nullopt;
  }
  return *amount;
}

bool TransferAmounts::IsTyped(TransferField field) const {
  return std::ranges::contains(typed_, field);
}

void TransferAmounts::Update() {
  FindCalculatedField();
  const std::optional<RateRatio> rate = CalculateValues();
  if (!direction_fixed_ && rate.has_value()) {
    rate_inverted_ = !IsAtLeastOne(*rate);
  }
  UpdateTexts(rate);
}

void TransferAmounts::FindCalculatedField() {
  market_rate_shown_ = typed_.size() < 2 && !IsTyped(TransferField::kRate) &&
                       market_rate_.has_value();
  // The kept fields: the typed ones, and the market rate as the oldest.
  std::vector<TransferField> kept = typed_;
  if (market_rate_shown_) {
    kept.insert(kept.begin(), TransferField::kRate);
  }
  calculated_.reset();
  if (kept.size() < 2) {
    return;
  }
  using enum TransferField;
  for (const TransferField field : {kAmountOut, kAmountIn, kRate}) {
    if (!std::ranges::contains(kept, field)) {
      calculated_ = field;
    }
  }
}

std::optional<RateRatio> TransferAmounts::CalculateValues() {
  constexpr TransferField kOut = TransferField::kAmountOut;
  constexpr TransferField kIn = TransferField::kAmountIn;

  std::optional<RateRatio> rate;
  if (IsTyped(TransferField::kRate)) {
    rate = typed_rate_;
  } else if (market_rate_shown_) {
    rate = market_rate_;
  }
  amount_out_ = IsTyped(kOut) ? ParseField(kOut, out_digits_) : std::nullopt;
  amount_in_ = IsTyped(kIn) ? ParseField(kIn, in_digits_) : std::nullopt;
  if (!calculated_.has_value()) {
    return rate;
  }
  switch (*calculated_) {
    case TransferField::kAmountOut:
      amount_out_ = amount_in_.has_value() && rate.has_value()
                        ? Enterable(ApplyRate(*amount_in_, Inverse(*rate),
                                              in_digits_, out_digits_))
                        : std::nullopt;
      break;
    case TransferField::kAmountIn:
      amount_in_ = amount_out_.has_value() && rate.has_value()
                       ? Enterable(ApplyRate(*amount_out_, *rate, out_digits_,
                                             in_digits_))
                       : std::nullopt;
      break;
    case TransferField::kRate:
      rate =
          amount_out_.has_value() && amount_in_.has_value()
              ? RateBetween(*amount_out_, out_digits_, *amount_in_, in_digits_)
              : std::nullopt;
      break;
  }
  return rate;
}

void TransferAmounts::UpdateTexts(std::optional<RateRatio> rate) {
  // Typed texts stay as typed; the others show the values, or nothing.
  if (!IsTyped(TransferField::kAmountOut)) {
    texts_.at(Index(TransferField::kAmountOut)) =
        amount_out_.has_value() ? FormatAmount(*amount_out_, out_digits_) : "";
  }
  if (!IsTyped(TransferField::kAmountIn)) {
    texts_.at(Index(TransferField::kAmountIn)) =
        amount_in_.has_value() ? FormatAmount(*amount_in_, in_digits_) : "";
  }
  if (!IsTyped(TransferField::kRate)) {
    texts_.at(Index(TransferField::kRate)) =
        rate.has_value() ? RateText(*rate) : "";
  }
}

}  // namespace mymoney::core

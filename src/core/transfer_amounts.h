#ifndef MYMONEY_CORE_TRANSFER_AMOUNTS_H_
#define MYMONEY_CORE_TRANSFER_AMOUNTS_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/rate_ratio.h"

namespace mymoney::core {

// The linked fields of a transfer between currencies (ADR-0021).
enum class TransferField : std::uint8_t {
  kAmountOut,  // what leaves the source account
  kAmountIn,   // what the target account receives
  kRate,
};

// The state behind the three linked fields of a transfer between two
// currencies (ADR-0021). Of the three, the two the user edited last are kept
// and the third is calculated from them. A field the user has not typed in
// (or has emptied) counts as older than every typed one; the market rate, if
// known, stands in for a rate the user has not typed, as the oldest field.
//
// The rate reads in the direction in which it is at least 1, until the user
// flips it or types a rate. Calculated amounts are rounded half away from
// zero to minor units; calculated rates and the market rate are rounded to
// kRateSignificantDigits significant digits, and the market rate is used as
// shown. Flipping keeps the rate exact, so the amounts do not change.
//
// Pure state, no I/O: a form copies Text() into its fields.
class TransferAmounts {
 public:
  static constexpr int kRateSignificantDigits = 6;

  // The decimal places of the source's and the target's currency.
  // Precondition: both are in 0..Currency::kMaxMinorDigits.
  TransferAmounts(int out_digits, int in_digits);

  // A stored transfer: both amounts count as typed, the rate is calculated.
  void Load(std::int64_t amount_out, std::int64_t amount_in);
  // The market rate, 1 unit out = `rate` units in; nullopt if none is known.
  void SetMarketRate(std::optional<RateRatio> rate);
  // The text the user typed into a field. An empty text makes the field
  // untyped again.
  void Edit(TransferField field, std::string_view text);
  // Shows the rate the other way round. The amounts do not change.
  void Flip();

  // The field's text: as typed, calculated, the market rate, or "".
  [[nodiscard]] std::string Text(TransferField field) const;
  [[nodiscard]] bool IsCalculated(TransferField field) const {
    return calculated_ == field;
  }
  // The rate field shows the market rate (not typed, not calculated).
  [[nodiscard]] bool IsMarketRate() const { return market_rate_shown_; }
  // false: "1 <out currency> = rate <in currency>"; true: the other way.
  [[nodiscard]] bool rate_inverted() const { return rate_inverted_; }
  // In minor units, typed or calculated; nullopt unless a positive amount
  // that can be entered (at most Money::kMaxInputMinorUnits).
  [[nodiscard]] std::optional<std::int64_t> amount_out() const {
    return amount_out_;
  }
  [[nodiscard]] std::optional<std::int64_t> amount_in() const {
    return amount_in_;
  }

 private:
  // The rate as text in the direction it is shown in.
  [[nodiscard]] std::string RateText(RateRatio rate) const;
  [[nodiscard]] std::optional<std::int64_t> ParseField(TransferField field,
                                                       int digits) const;
  [[nodiscard]] bool IsTyped(TransferField field) const;
  // Works out the calculated field, the values and the texts.
  void Update();
  // Sets calculated_ and market_rate_shown_ from the typed fields.
  void FindCalculatedField();
  // Sets the amounts, typed or calculated; returns the rate in use (typed,
  // market or calculated) in the direction out -> in.
  std::optional<RateRatio> CalculateValues();
  void UpdateTexts(std::optional<RateRatio> rate);

  int out_digits_;
  int in_digits_;
  std::array<std::string, 3> texts_;  // indexed by TransferField
  // The typed fields that are kept: at most two, the last edited last.
  std::vector<TransferField> typed_;
  std::optional<RateRatio> typed_rate_;   // out -> in, exact; if valid
  std::optional<RateRatio> market_rate_;  // out -> in, rounded as shown
  bool rate_inverted_ = false;
  bool direction_fixed_ = false;  // the user flipped or typed a rate
  // Results of Update().
  std::optional<TransferField> calculated_;
  bool market_rate_shown_ = false;
  std::optional<std::int64_t> amount_out_;
  std::optional<std::int64_t> amount_in_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_TRANSFER_AMOUNTS_H_

#ifndef MYMONEY_CORE_CURRENCY_H_
#define MYMONEY_CORE_CURRENCY_H_

#include <cstdint>

#include "core/currency_code.h"
#include "core/error.h"

namespace mymoney::core {

// Where a currency's exchange rates come from (ADR-0020).
enum class RateSource : std::uint8_t {
  kAuto,    // the ECB if its feed has the currency, else the CBR, else manual
  kEcb,     // only the ECB feed
  kCbr,     // only the CBR feed
  kManual,  // only rates entered by hand
  kOff,     // nothing is downloaded and no rate is expected
};

// A currency known to the application, with the number of digits after the
// decimal point of its minor unit: EUR 2 (cents), JPY 0, KWD 3.
class Currency {
 public:
  static constexpr int kMaxMinorDigits = 4;

  [[nodiscard]] static Result<Currency> Create(
      CurrencyCode code, int minor_digits,
      RateSource rate_source = RateSource::kAuto);

  [[nodiscard]] CurrencyCode code() const { return code_; }
  [[nodiscard]] int minor_digits() const { return minor_digits_; }
  [[nodiscard]] RateSource rate_source() const { return rate_source_; }

  friend bool operator==(const Currency&, const Currency&) = default;

 private:
  Currency(CurrencyCode code, int minor_digits, RateSource rate_source)
      : code_(code), minor_digits_(minor_digits), rate_source_(rate_source) {}

  CurrencyCode code_;
  int minor_digits_;
  RateSource rate_source_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_CURRENCY_H_

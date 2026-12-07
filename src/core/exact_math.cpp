#include "core/exact_math.h"

#include <cstdint>
#include <limits>
#include <optional>

#include "core/check.h"

namespace mymoney::core {
namespace {

// MSVC has no 128-bit integer type, so the product is kept as two halves.
struct UInt128 {
  std::uint64_t high;
  std::uint64_t low;
};

constexpr std::uint64_t kLow32Bits = 0xFFFF'FFFF;

// The absolute value as unsigned: also correct for INT64_MIN (2^63).
constexpr std::uint64_t Magnitude(std::int64_t value) {
  const auto bits = static_cast<std::uint64_t>(value);
  return value < 0 ? 0 - bits : bits;
}

// a * b with 128 bits, from four 32 x 32 -> 64 bit products.
constexpr UInt128 Multiply(std::uint64_t a, std::uint64_t b) {
  const std::uint64_t a_low = a & kLow32Bits;
  const std::uint64_t a_high = a >> 32U;
  const std::uint64_t b_low = b & kLow32Bits;
  const std::uint64_t b_high = b >> 32U;

  const std::uint64_t low_low = a_low * b_low;
  const std::uint64_t high_low = a_high * b_low;
  const std::uint64_t low_high = a_low * b_high;
  const std::uint64_t high_high = a_high * b_high;

  // The middle column: at most 2 * (2^32 - 1) + (2^32 - 1)^2 = 2^64 - 1, so it
  // cannot overflow.
  const std::uint64_t middle =
      (low_low >> 32U) + (high_low & kLow32Bits) + low_high;
  return {
      .high = high_high + (high_low >> 32U) + (middle >> 32U),
      .low = (middle << 32U) | (low_low & kLow32Bits),
  };
}

struct Division {
  std::uint64_t quotient;
  std::uint64_t remainder;
};

// dividend / divisor by binary long division. Precondition: dividend.high <
// divisor, so the quotient fits into 64 bits.
constexpr Division Divide(UInt128 dividend, std::uint64_t divisor) {
  std::uint64_t remainder = dividend.high;
  std::uint64_t quotient = 0;
  // Bring down the bits of the low half one by one, from bit 63 to bit 0.
  for (std::uint64_t mask = std::uint64_t{1} << 63U; mask != 0; mask >>= 1U) {
    // remainder < divisor here, so 2 * remainder + 1 < 2 * divisor: one
    // subtraction is enough. A carry out of bit 63 means the true value is
    // >= 2^64 > divisor; the unsigned subtraction then wraps to the right
    // result.
    const bool carry = (remainder >> 63U) != 0;
    remainder = (remainder << 1U) | ((dividend.low & mask) != 0 ? 1U : 0U);
    quotient <<= 1U;
    if (carry || remainder >= divisor) {
      remainder -= divisor;
      quotient |= 1U;
    }
  }
  return {.quotient = quotient, .remainder = remainder};
}

}  // namespace

std::optional<std::int64_t> MultiplyDivideRounded(std::int64_t value,
                                                  std::int64_t numerator,
                                                  std::int64_t denominator) {
  Check(denominator > 0, "MultiplyDivideRounded needs a positive denominator");

  const bool negative = (value < 0) != (numerator < 0);
  const auto divisor = static_cast<std::uint64_t>(denominator);
  const UInt128 product = Multiply(Magnitude(value), Magnitude(numerator));
  if (product.high >= divisor) {
    return std::nullopt;  // the quotient alone needs more than 64 bits
  }
  const auto [quotient, remainder] = Divide(product, divisor);

  // The largest magnitude int64 can hold: 2^63 - 1, or 2^63 when negative.
  const std::uint64_t limit =
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) +
      (negative ? 1U : 0U);
  // Half away from zero: round up when the remainder is at least half the
  // divisor. remainder < divisor < 2^63, so doubling it cannot overflow.
  const bool round_up = remainder * 2 >= divisor;
  if (quotient > limit || (round_up && quotient == limit)) {
    return std::nullopt;
  }
  const std::uint64_t magnitude = quotient + (round_up ? 1U : 0U);

  if (!negative) {
    return static_cast<std::int64_t>(magnitude);
  }
  // -magnitude without overflow: 2^63 becomes INT64_MIN.
  return magnitude == limit ? std::numeric_limits<std::int64_t>::min()
                            : -static_cast<std::int64_t>(magnitude);
}

}  // namespace mymoney::core

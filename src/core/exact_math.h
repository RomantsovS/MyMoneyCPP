#ifndef MYMONEY_CORE_EXACT_MATH_H_
#define MYMONEY_CORE_EXACT_MATH_H_

// Exact integer arithmetic for currency conversion (ADR-0020).

#include <cstdint>
#include <optional>

namespace mymoney::core {

// Returns value * numerator / denominator, rounded half away from zero, or
// nullopt if the result does not fit into int64.
//
// The product is computed with 128 bits, so it may exceed int64 as long as the
// result fits: MultiplyDivideRounded(10^15, 10^8, 10^8) == 10^15. Examples of
// the rounding: 5 * 1 / 2 == 3, -5 * 1 / 2 == -3, 7 * 1 / 3 == 2.
//
// Precondition: denominator > 0.
[[nodiscard]] std::optional<std::int64_t> MultiplyDivideRounded(
    std::int64_t value, std::int64_t numerator, std::int64_t denominator);

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_EXACT_MATH_H_

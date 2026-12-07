#ifndef MYMONEY_CORE_CURRENCY_CODE_H_
#define MYMONEY_CORE_CURRENCY_CODE_H_

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/error.h"

namespace mymoney::core {

namespace internal {
// Intentionally never defined and not constexpr. Calling it while a consteval
// function is evaluated makes that evaluation fail, so an invalid currency
// literal becomes a compile error that mentions this name.
void InvalidCurrencyCodeLiteral();
}  // namespace internal

// A currency code: 3 to 5 uppercase ASCII letters (ADR-0020). ISO 4217 codes
// have three ("EUR"); longer ones name currencies outside ISO 4217 ("USDT").
class CurrencyCode {
 public:
  static constexpr std::size_t kMinLength = 3;
  static constexpr std::size_t kMaxLength = 5;

  // A literal checked at compile time: CurrencyCode("EUR").
  // CurrencyCode("eu") does not compile. Use Parse() for runtime text.
  consteval explicit CurrencyCode(std::string_view code)
      : letters_(LettersOrFail(code)),
        length_(static_cast<std::uint8_t>(code.size())) {}

  // Checks runtime text, e.g. from a file or user input.
  [[nodiscard]] static Result<CurrencyCode> Parse(std::string_view text);

  [[nodiscard]] static constexpr bool IsValid(std::string_view text) {
    return text.size() >= kMinLength && text.size() <= kMaxLength &&
           std::ranges::all_of(text,
                               [](char c) { return c >= 'A' && c <= 'Z'; });
  }

  // The code as text, e.g. "EUR". Valid as long as this object lives.
  [[nodiscard]] constexpr std::string_view code() const {
    return {letters_.data(), length_};
  }

  friend constexpr bool operator==(const CurrencyCode&,
                                   const CurrencyCode&) = default;
  friend constexpr auto operator<=>(const CurrencyCode&,
                                    const CurrencyCode&) = default;

 private:
  // The letters, padded with '\0'. '\0' sorts before every letter, so the
  // defaulted comparison orders codes like text: "USD" < "USDT" < "USE".
  using Letters = std::array<char, kMaxLength>;

  constexpr CurrencyCode(Letters letters, std::size_t length)
      : letters_(letters), length_(static_cast<std::uint8_t>(length)) {}

  // Precondition: IsValid(code).
  static constexpr Letters ToLetters(std::string_view code) {
    Letters letters{};
    std::ranges::copy(code, letters.begin());
    return letters;
  }

  static consteval Letters LettersOrFail(std::string_view code) {
    if (!IsValid(code)) {
      internal::InvalidCurrencyCodeLiteral();
    }
    return ToLetters(code);
  }

  Letters letters_;
  std::uint8_t length_;  // follows from letters_; compared after them
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_CURRENCY_CODE_H_

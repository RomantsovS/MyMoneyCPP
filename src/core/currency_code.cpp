#include "core/currency_code.h"

#include <format>
#include <string_view>

#include "core/error.h"

namespace mymoney::core {

Result<CurrencyCode> CurrencyCode::Parse(std::string_view text) {
  if (!IsValid(text)) {
    return MakeError(
        ErrorCode::kInvalidArgument,
        std::format("invalid currency code '{}': expected {} to {} letters A-Z",
                    text, kMinLength, kMaxLength));
  }
  return CurrencyCode(ToLetters(text), text.size());
}

}  // namespace mymoney::core

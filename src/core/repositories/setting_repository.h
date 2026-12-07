#ifndef MYMONEY_CORE_REPOSITORIES_SETTING_REPOSITORY_H_
#define MYMONEY_CORE_REPOSITORIES_SETTING_REPOSITORY_H_

#include <optional>
#include <string>
#include <string_view>

#include "core/error.h"

namespace mymoney::core {

// The application's settings, stored in the database so the backup keeps them
// and the CLI sees them (ADR-0020): key -> text value. What a key means and
// how its value is parsed is up to the code that owns the key.
class SettingRepository {
 public:
  virtual ~SettingRepository() = default;

  // The value of `key`, or nullopt if it was never set.
  // Precondition: `key` is not empty.
  [[nodiscard]] virtual Result<std::optional<std::string>> Get(
      std::string_view key) = 0;
  // Stores `value` for `key`, replacing the old value.
  // Precondition: `key` is not empty.
  [[nodiscard]] virtual Status Set(std::string_view key,
                                   std::string_view value) = 0;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_REPOSITORIES_SETTING_REPOSITORY_H_

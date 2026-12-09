#include "core/validation.h"

#include <algorithm>
#include <format>
#include <string_view>

#include "core/error.h"

namespace mymoney::core {
namespace {

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

}  // namespace

Status ValidateName(std::string_view name, std::string_view what) {
  if (std::ranges::all_of(name, IsSpace)) {
    return MakeError(ErrorCode::kInvalidArgument,
                     std::format("{} name must not be empty", what));
  }
  return {};
}

std::string_view TrimName(std::string_view name) {
  while (!name.empty() && IsSpace(name.front())) {
    name.remove_prefix(1);
  }
  while (!name.empty() && IsSpace(name.back())) {
    name.remove_suffix(1);
  }
  return name;
}

}  // namespace mymoney::core

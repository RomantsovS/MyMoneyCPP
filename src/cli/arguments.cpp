#include "cli/arguments.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

#include "core/error.h"

namespace mymoney::cli {
namespace {

constexpr std::string_view kOptionPrefix = "--";
// The options that take no value: --help, and --all of 'labels' (ADR-0024).
constexpr std::array<std::string_view, 3> kFlags{"help", "all", "replace"};

}  // namespace

core::Result<ParsedArguments> ParseArguments(
    std::span<const std::string_view> arguments) {
  ParsedArguments parsed;
  bool options_ended = false;

  for (auto it = arguments.begin(); it != arguments.end(); ++it) {
    const std::string_view argument = *it;
    if (options_ended || !argument.starts_with(kOptionPrefix)) {
      parsed.positionals.push_back(argument);
      continue;
    }
    if (argument == kOptionPrefix) {
      options_ended = true;
      continue;
    }

    std::string_view name = argument.substr(kOptionPrefix.size());
    std::string_view value;
    if (const std::size_t equals = name.find('=');
        equals != std::string_view::npos) {
      value = name.substr(equals + 1);
      name = name.substr(0, equals);
    } else if (!std::ranges::contains(kFlags, name)) {
      if (std::next(it) == arguments.end()) {
        return core::MakeError(core::ErrorCode::kInvalidArgument,
                               std::format("option --{} needs a value", name));
      }
      value = *++it;  // the next argument is the value
    }

    parsed.options.emplace(std::string(name), std::string(value));
  }
  return parsed;
}

bool IsYes(std::string_view answer) {
  constexpr std::string_view kSpace = " \t\r\n";
  const std::size_t first = answer.find_first_not_of(kSpace);
  if (first == std::string_view::npos) {
    return false;
  }
  std::string word(
      answer.substr(first, answer.find_last_not_of(kSpace) - first + 1));
  for (char& letter : word) {
    if (letter >= 'A' && letter <= 'Z') {
      letter = static_cast<char>(letter - 'A' + 'a');
    }
  }
  return word == "y" || word == "yes";
}

}  // namespace mymoney::cli

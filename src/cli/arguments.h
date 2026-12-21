#ifndef MYMONEY_CLI_ARGUMENTS_H_
#define MYMONEY_CLI_ARGUMENTS_H_

#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"

namespace mymoney::cli {

// Option name (without "--") -> value; flags (--help, --all, --replace) have
// "". A multimap: an option given twice is kept twice, in order, and Prepare()
// decides whether the command allows that (--share, ADR-0023).
// std::less<> allows lookups with a std::string_view.
using Options = std::multimap<std::string, std::string, std::less<>>;

// The command line split into positionals and options (ADR-0014). The
// positionals point into the original argument strings.
struct ParsedArguments {
  std::vector<std::string_view> positionals;
  Options options;
};

// Splits arguments (without the program name):
//   positional        -> positionals
//   --name value      -> options["name"] = "value"
//   --name=value      -> options["name"] = "value"
//   --help, --all, --replace -> options["help"] = ""  (flags: no value)
//   --                -> everything after it is positional
// kInvalidArgument for an option without a value.
[[nodiscard]] core::Result<ParsedArguments> ParseArguments(
    std::span<const std::string_view> arguments);

// An answer to a yes/no question: "y" or "yes" in any case, spaces around
// allowed. Everything else is no.
[[nodiscard]] bool IsYes(std::string_view answer);

}  // namespace mymoney::cli

#endif  // MYMONEY_CLI_ARGUMENTS_H_

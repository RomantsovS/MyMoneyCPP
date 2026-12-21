#ifndef MYMONEY_CLI_ENVIRONMENT_H_
#define MYMONEY_CLI_ENVIRONMENT_H_

// What the CLI needs from the operating system: the local date and time,
// the default database location and the terminal. Kept apart from the
// commands, which get all of it injected.

#include <chrono>
#include <filesystem>
#include <string_view>

#include "core/error.h"

namespace mymoney::cli {

// Today's date in the local time zone.
[[nodiscard]] std::chrono::year_month_day LocalToday();

// The local date and time, to the second.
[[nodiscard]] std::chrono::local_seconds LocalNow();

// Whether stdin is a terminal, so a question can be answered there.
[[nodiscard]] bool StdinIsTerminal();

// Prints `question` on stderr and reads one line from stdin: whether it is
// yes (IsYes). End of input is no.
[[nodiscard]] bool AskOnTerminal(std::string_view question);

// <per-user data folder>/MyMoney/mymoney.sqlite (ADR-0014):
//   Windows: %LOCALAPPDATA%;  Linux: $XDG_DATA_HOME or ~/.local/share.
// kNotFound if the needed environment variables are not set.
[[nodiscard]] core::Result<std::filesystem::path> DefaultDatabasePath();

}  // namespace mymoney::cli

#endif  // MYMONEY_CLI_ENVIRONMENT_H_

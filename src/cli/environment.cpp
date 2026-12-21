#include "cli/environment.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <optional>
#include <print>
#include <string>
#include <string_view>

#include "cli/arguments.h"
#include "core/error.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace mymoney::cli {
namespace {

std::optional<std::string> GetEnvironment(const char* name) {
#ifdef _MSC_VER
#pragma warning(push)
// MSVC suggests _dupenv_s; getenv is fine here: we only read, single-threaded.
#pragma warning(disable : 4996)
#endif
  const char* value = std::getenv(name);
#ifdef _MSC_VER
#pragma warning(pop)
#endif
  if (value == nullptr || *value == '\0') {
    return std::nullopt;
  }
  return std::string(value);
}

}  // namespace

std::chrono::year_month_day LocalToday() {
  return std::chrono::year_month_day(
      std::chrono::floor<std::chrono::days>(LocalNow()));
}

std::chrono::local_seconds LocalNow() {
  const std::time_t now = std::time(nullptr);
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &now);
#else
  localtime_r(&now, &local);
#endif
  const std::chrono::year_month_day date{
      std::chrono::year{local.tm_year + 1900},
      std::chrono::month{static_cast<unsigned>(local.tm_mon + 1)},
      std::chrono::day{static_cast<unsigned>(local.tm_mday)}};
  return std::chrono::local_days(date) + std::chrono::hours(local.tm_hour) +
         std::chrono::minutes(local.tm_min) +
         std::chrono::seconds(local.tm_sec);
}

bool StdinIsTerminal() {
#ifdef _WIN32
  // _isatty() is true for any character device, NUL included; only a
  // console has a console mode.
  DWORD mode = 0;
  return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
#else
  return isatty(fileno(stdin)) != 0;
#endif
}

bool AskOnTerminal(std::string_view question) {
  std::print(stderr, "{}", question);
  std::string answer;
  return std::getline(std::cin, answer) && IsYes(answer);
}

core::Result<std::filesystem::path> DefaultDatabasePath() {
#ifdef _WIN32
  const std::optional<std::string> base = GetEnvironment("LOCALAPPDATA");
#else
  std::optional<std::string> base = GetEnvironment("XDG_DATA_HOME");
  if (!base.has_value()) {
    base = GetEnvironment("HOME").transform(
        [](const std::string& home) { return home + "/.local/share"; });
  }
#endif
  if (!base.has_value()) {
    return core::MakeError(core::ErrorCode::kNotFound,
                           "cannot find the user data folder; use --db FILE");
  }
  return std::filesystem::path(*base) / "MyMoney" / "mymoney.sqlite";
}

}  // namespace mymoney::cli

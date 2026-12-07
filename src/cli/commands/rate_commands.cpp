// Exchange rate commands (ADR-0020): rate list, rate set, rate import.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cli/command_table.h"
#include "cli/commands/command_helpers.h"
#include "cli/commands/commands.h"
#include "cli/context.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/rate_feed.h"
#include "core/services/rate_update_service.h"

namespace mymoney::cli::commands {
namespace {

// A rate older than this is marked on the Currencies page and in rate list.
constexpr std::chrono::days kOldAfter{7};

std::string_view OriginText(core::RateOrigin origin) {
  switch (origin) {
    case core::RateOrigin::kEcb:
      return "ecb";
    case core::RateOrigin::kCbr:
      return "cbr";
    case core::RateOrigin::kManual:
      return "manual";
  }
  return "?";
}

bool IsOld(std::chrono::year_month_day date,
           std::chrono::year_month_day today) {
  return std::chrono::sys_days(today) - std::chrono::sys_days(date) > kOldAfter;
}

// One row of `rate list`: the currency, its source and its latest rate.
core::Result<std::vector<std::string>> CurrencyRow(
    Context& context, const core::Currency& currency) {
  const std::string code(currency.code().code());
  if (currency.code() == core::kRootCurrency) {
    return std::vector<std::string>{code, "", "root of all rates", "", "", ""};
  }
  const std::string source(RateSourceText(currency.rate_source()));
  return context.rates->GetLatest(currency.code(), context.today)
      .transform([&](const std::optional<core::ExchangeRate>& rate) {
        if (!rate.has_value()) {
          return std::vector<std::string>{code, source, "no rate", "", "", ""};
        }
        const bool old = currency.rate_source() != core::RateSource::kOff &&
                         IsOld(rate->date(), context.today);
        return std::vector<std::string>{
            code,
            source,
            core::DescribeRate(*rate),
            core::FormatDate(rate->date()),
            std::string(OriginText(rate->origin())),
            old ? "old" : "",
        };
      });
}

// rate list: every currency with its latest rate.
core::Result<std::string> ListLatest(Context& context) {
  const core::Result<std::vector<core::Currency>> currencies =
      context.currencies->List();
  if (!currencies) {
    return std::unexpected(currencies.error());
  }
  if (currencies->empty()) {
    return std::string("No currencies yet. Add one with 'currency add'.\n");
  }
  TextTable table(std::vector<TextTable::Align>(6, TextTable::Align::kLeft));
  for (const core::Currency& currency : *currencies) {
    core::Result<std::vector<std::string>> row = CurrencyRow(context, currency);
    if (!row) {
      return std::unexpected(row.error());
    }
    table.AddRow(std::move(*row));
  }
  return table.Render();
}

// rate list CODE: the currency's rates, newest first.
core::Result<std::string> ListOne(const Context& context,
                                  core::CurrencyCode code) {
  const core::Result<core::Currency> currency = context.currencies->Get(code);
  if (!currency) {
    return std::unexpected(currency.error());
  }
  return context.rates->List(code).transform(
      [&](const std::vector<core::ExchangeRate>& rates) {
        if (rates.empty()) {
          return std::format("No rates of {} yet.\n", code.code());
        }
        TextTable table(
            std::vector<TextTable::Align>(3, TextTable::Align::kLeft));
        for (const core::ExchangeRate& rate : rates) {
          table.AddRow({
              core::FormatDate(rate.date()),
              core::DescribeRate(rate),
              std::string(OriginText(rate.origin())),
          });
        }
        return table.Render();
      });
}

core::Result<std::int64_t> ParseValue(std::string_view text) {
  const char separator = text.contains(',') ? ',' : '.';
  const std::optional<std::int64_t> value =
      core::ParseRateValue(text, separator);
  if (!value.has_value() || *value == 0) {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        std::format("invalid rate '{}': expected a positive number with at "
                    "most 8 decimals",
                    text));
  }
  return *value;
}

core::Result<std::int64_t> ParseUnits(std::optional<std::string_view> text) {
  constexpr std::size_t kMaxDigits = 12;
  if (!text.has_value()) {
    return 1;
  }
  const auto invalid = [&] {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        std::format("--units must be a positive whole number, got '{}'",
                    *text));
  };
  if (text->empty() || text->size() > kMaxDigits ||
      !std::ranges::all_of(*text,
                           [](char c) { return c >= '0' && c <= '9'; })) {
    return invalid();
  }
  std::int64_t units = 0;
  for (const char digit : *text) {
    units = (units * 10) + (digit - '0');
  }
  if (units == 0) {
    return invalid();
  }
  return units;
}

core::Result<std::string> ReadFile(std::string_view path) {
  const std::ifstream file{std::string(path), std::ios::binary};
  if (!file) {
    return core::MakeError(core::ErrorCode::kNotFound,
                           std::format("cannot read the file '{}'", path));
  }
  std::ostringstream text;
  text << file.rdbuf();
  return std::move(text).str();
}

std::string Codes(const std::vector<core::CurrencyCode>& codes) {
  std::string text;
  for (const core::CurrencyCode code : codes) {
    text += text.empty() ? "" : ", ";
    text += code.code();
  }
  return text;
}

// "1 rate", "5 rates".
std::string Rates(std::size_t count) {
  return std::format("{} rate{}", count, count == 1 ? "" : "s");
}

std::string ReportText(const core::ParsedFeed& feed,
                       const core::RateUpdateReport& report) {
  std::string text = std::format(
      "Read the {} feed of {} ({}).\n", core::RateFeedName(feed.feed),
      core::FormatDate(feed.date), Rates(feed.rates.size()));
  if (report.stored.empty()) {
    text += "No new rates stored.\n";
  } else {
    TextTable table(std::vector<TextTable::Align>(3, TextTable::Align::kLeft));
    for (const core::ExchangeRate& rate : report.stored) {
      table.AddRow({
          "  " + std::string(rate.currency().code()),
          core::DescribeRate(rate),
          core::FormatDate(rate.date()),
      });
    }
    text += std::format("Stored {}:\n{}", Rates(report.stored.size()),
                        table.Render());
  }
  if (!report.added_currencies.empty()) {
    text += std::format("Added currencies the rates are quoted in: {}.\n",
                        Codes(report.added_currencies));
  }
  if (!report.without_feed.empty()) {
    text +=
        std::format("No feed has rates for {}: enter them with 'rate set'.\n",
                    Codes(report.without_feed));
  }
  for (const std::string& problem : report.problems) {
    text += std::format("Problem: {}.\n", problem);
  }
  return text;
}

}  // namespace

// rate list [<CODE>]
core::Result<std::string> RateList(Context& context, const CommandCall& call) {
  if (call.arguments.empty()) {
    return ListLatest(context);
  }
  return core::CurrencyCode::Parse(call.arguments.front())
      .and_then(
          [&](core::CurrencyCode code) { return ListOne(context, code); });
}

// rate set <CODE> <rate> --quote CODE [--units N] [--date D]
core::Result<std::string> RateSet(Context& context, const CommandCall& call) {
  const core::Result<core::CurrencyCode> currency =
      core::CurrencyCode::Parse(call.arguments.at(0));
  if (!currency) {
    return std::unexpected(currency.error());
  }
  const core::Result<std::int64_t> value = ParseValue(call.arguments.at(1));
  if (!value) {
    return std::unexpected(value.error());
  }
  const core::Result<core::CurrencyCode> quote =
      core::CurrencyCode::Parse(call.Option("quote").value_or(""));
  if (!quote) {
    return std::unexpected(quote.error());
  }
  const core::Result<std::int64_t> units = ParseUnits(call.Option("units"));
  if (!units) {
    return std::unexpected(units.error());
  }
  const core::Result<std::chrono::year_month_day> date =
      DateOption(call, "date", context.today);
  if (!date) {
    return std::unexpected(date.error());
  }
  return context.rate_service
      ->SetManualRate({
          .currency = *currency,
          .quote = *quote,
          .date = *date,
          .base = core::RateBase::kCurrency,
          .units = *units,
          .value = *value,
          .origin = core::RateOrigin::kManual,
      })
      .transform([](const core::ExchangeRate& rate) {
        return std::format(
            "Set a manual rate of {} on {}: {}.\n", rate.currency().code(),
            core::FormatDate(rate.date()), core::DescribeRate(rate));
      });
}

// rate import <file.xml>
core::Result<std::string> RateImport(Context& context,
                                     const CommandCall& call) {
  const core::Result<std::string> text = ReadFile(call.arguments.front());
  if (!text) {
    return std::unexpected(text.error());
  }
  // A file that is not a readable feed is an error here, not just a problem
  // of the report as for a download.
  const core::Result<core::ParsedFeed> feed =
      core::DetectRateFeed(*text).and_then([&](core::RateFeed detected) {
        return core::ParseRateFeed(detected, *text);
      });
  if (!feed) {
    return std::unexpected(feed.error());
  }
  const std::vector<core::FetchedFeed> fetched{
      {.feed = feed->feed, .body = *text},
  };
  return context.rate_update_service->Store(fetched, context.today)
      .transform([&](const core::RateUpdateReport& report) {
        return ReportText(*feed, report);
      });
}

}  // namespace mymoney::cli::commands

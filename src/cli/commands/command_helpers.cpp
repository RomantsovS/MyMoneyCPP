#include "cli/commands/command_helpers.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cli/command_table.h"
#include "cli/context.h"
#include "core/account.h"
#include "core/amount_text.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/repositories/currency_repository.h"
#include "core/strong_id.h"

namespace mymoney::cli::commands {

core::Result<std::string> AccountLabel(const Context& context,
                                       const core::Account& account) {
  if (!account.person_id.has_value()) {
    return account.name;
  }
  return context.persons->Get(*account.person_id)
      .transform([&](const core::Person& person) {
        return std::format("{} · {}", person.name, account.currency.code());
      });
}

core::Result<AccountNames> LoadAccountNames(const Context& context) {
  AccountNames names;
  const core::Result<std::vector<core::Account>> own = context.accounts->List();
  if (!own) {
    return std::unexpected(own.error());
  }
  for (const core::Account& account : *own) {
    names.labels.emplace(account.id, account.name);
  }
  const core::Result<std::vector<core::Person>> persons =
      context.persons->List();
  if (!persons) {
    return std::unexpected(persons.error());
  }
  std::map<core::PersonId, std::string> person_names;
  for (const core::Person& person : *persons) {
    person_names.emplace(person.id, person.name);
  }
  return context.accounts->ListDebtAccounts().transform(
      [&](const std::vector<core::Account>& debts) {
        for (const core::Account& account : debts) {
          const std::string& name = person_names.at(*account.person_id);
          names.labels.emplace(
              account.id,
              std::format("{} · {}", name, account.currency.code()));
          names.persons.emplace(account.id, name);
        }
        return std::move(names);
      });
}

std::optional<PersonRef> ParsePersonRef(std::string_view text) {
  if (!text.starts_with('@')) {
    return std::nullopt;
  }
  text.remove_prefix(1);
  if (const std::size_t colon = text.rfind(':');
      colon != std::string_view::npos) {
    if (const core::Result<core::CurrencyCode> currency =
            core::CurrencyCode::Parse(text.substr(colon + 1))) {
      return PersonRef{.name = text.substr(0, colon), .currency = *currency};
    }
  }
  return PersonRef{.name = text, .currency = std::nullopt};
}

core::Result<std::vector<core::Label>> LabelOptions(const Context& context,
                                                    const CommandCall& call) {
  std::vector<core::Label> labels;
  for (const std::string_view name : call.OptionValues("label")) {
    core::Result<core::Label> label = context.labels->GetByName(name);
    if (!label) {
      if (label.error().code != core::ErrorCode::kNotFound) {
        return std::unexpected(std::move(label).error());
      }
      return core::MakeError(
          core::ErrorCode::kNotFound,
          std::format("no label '{}'; add it with 'label add'", name));
    }
    labels.push_back(std::move(*label));
  }
  return labels;
}

std::string LabelsText(std::vector<std::string> names) {
  if (names.empty()) {
    return {};
  }
  std::ranges::sort(names);
  std::string text;
  for (const std::string& name : names) {
    text += std::format("{}{}", text.empty() ? "[" : ", ", name);
  }
  return text + "]";
}

core::Result<std::string> SharesNote(const core::OperationDraft& draft,
                                     const AccountNames& names,
                                     MoneyText& money) {
  if (!draft.has_shares()) {
    return std::string();
  }
  const core::Money total = -draft.movements().front().amount;
  return money.Digits(total.currency()).transform([&](int digits) {
    std::int64_t yours = total.minor_units();
    std::string others;
    for (const core::Share& share : draft.shares()) {
      yours -= share.amount.minor_units();
      others +=
          std::format("{}{} {}", others.empty() ? "" : ", ",
                      names.persons.at(share.account_id),
                      core::FormatAmount(share.amount.minor_units(), digits));
    }
    return std::format("your share {} · {}", core::FormatAmount(yours, digits),
                       others);
  });
}

core::Result<std::optional<core::CurrencyCode>> TargetCurrency(
    const Context& context, const CommandCall& call) {
  const std::optional<std::string_view> text = call.Option("in");
  if (!text.has_value()) {
    return std::nullopt;
  }
  return core::CurrencyCode::Parse(*text)
      .and_then([&](core::CurrencyCode code) {
        return context.currencies->Get(code);
      })
      .transform([](const core::Currency& currency) {
        return std::optional(currency.code());
      });
}

MoneyText::MoneyText(core::CurrencyRepository* currencies)
    : currencies_(currencies) {
  core::Check(currencies_ != nullptr, "MoneyText needs a CurrencyRepository");
}

core::Result<int> MoneyText::Digits(core::CurrencyCode currency) {
  if (const auto it = digits_.find(currency); it != digits_.end()) {
    return it->second;
  }
  return currencies_->Get(currency).transform([&](const core::Currency& known) {
    digits_.emplace(currency, known.minor_digits());
    return known.minor_digits();
  });
}

core::Result<core::Money> MoneyText::Parse(std::string_view text,
                                           core::CurrencyCode currency) {
  return Digits(currency)
      .and_then([&](int digits) { return core::ParseAmount(text, digits); })
      .transform([&](std::int64_t minor_units) {
        return core::Money(minor_units, currency);
      });
}

core::Result<std::string> MoneyText::Format(const core::Money& money) {
  return Digits(money.currency()).transform([&](int digits) {
    return std::format("{} {}", core::FormatAmount(money.minor_units(), digits),
                       money.currency().code());
  });
}

std::string_view OperationTypeName(core::OperationType type) {
  switch (type) {
    case core::OperationType::kExpense:
      return "expense";
    case core::OperationType::kIncome:
      return "income";
    case core::OperationType::kTransfer:
      return "transfer";
    case core::OperationType::kRefund:
      return "refund";
  }
  core::CheckFailed("unknown OperationType", std::source_location::current());
}

std::string_view RateSourceText(core::RateSource source) {
  switch (source) {
    case core::RateSource::kAuto:
      return "auto";
    case core::RateSource::kEcb:
      return "ecb";
    case core::RateSource::kCbr:
      return "cbr";
    case core::RateSource::kManual:
      return "manual";
    case core::RateSource::kOff:
      return "off";
  }
  core::CheckFailed("unknown RateSource", std::source_location::current());
}

core::Result<core::RateSource> ParseRateSource(std::string_view text) {
  for (const core::RateSource source : {
           core::RateSource::kAuto,
           core::RateSource::kEcb,
           core::RateSource::kCbr,
           core::RateSource::kManual,
           core::RateSource::kOff,
       }) {
    if (text == RateSourceText(source)) {
      return source;
    }
  }
  return core::MakeError(
      core::ErrorCode::kInvalidArgument,
      std::format("--rates must be auto, ecb, cbr, manual or off, got '{}'",
                  text));
}

core::Result<std::chrono::year_month_day> DateOption(
    const CommandCall& call, std::string_view name,
    std::chrono::year_month_day fallback) {
  const std::optional<std::string_view> text = call.Option(name);
  if (!text.has_value()) {
    return fallback;
  }
  return core::ParseDate(*text);
}

core::Result<std::optional<std::chrono::year_month_day>> OptionalDateOption(
    const CommandCall& call, std::string_view name) {
  const std::optional<std::string_view> text = call.Option(name);
  if (!text.has_value()) {
    return std::nullopt;
  }
  return core::ParseDate(*text).transform([](std::chrono::year_month_day date) {
    return std::optional<std::chrono::year_month_day>(date);
  });
}

std::size_t DisplayWidth(std::string_view text) {
  // Count every byte except UTF-8 continuation bytes (binary 10xxxxxx).
  return static_cast<std::size_t>(std::ranges::count_if(text, [](char c) {
    return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U;
  }));
}

TextTable::TextTable(std::vector<Align> alignment)
    : alignment_(std::move(alignment)) {}

void TextTable::AddRow(std::vector<std::string> cells) {
  core::Check(cells.size() == alignment_.size(),
              "TextTable row has the wrong number of cells");
  rows_.push_back(std::move(cells));
}

std::string TextTable::Render() const {
  std::vector<std::size_t> widths(alignment_.size(), 0);
  for (const std::vector<std::string>& row : rows_) {
    for (std::size_t column = 0; column < row.size(); ++column) {
      widths.at(column) =
          std::max(widths.at(column), DisplayWidth(row.at(column)));
    }
  }

  std::string text;
  for (const std::vector<std::string>& row : rows_) {
    std::string line;
    bool first = true;
    for (std::size_t column = 0; column < row.size(); ++column) {
      if (widths.at(column) == 0) {
        continue;  // empty in every row: left out
      }
      const std::string& cell = row.at(column);
      const std::string padding(widths.at(column) - DisplayWidth(cell), ' ');
      if (!first) {
        line += "  ";
      }
      first = false;
      line += alignment_.at(column) == Align::kRight ? padding + cell
                                                     : cell + padding;
    }
    // No trailing spaces (left-aligned last columns are padded).
    line.erase(line.find_last_not_of(' ') + 1);
    text += line + '\n';
  }
  return text;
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

}  // namespace mymoney::cli::commands

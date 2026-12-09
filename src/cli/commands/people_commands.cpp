// People and their debts (ADR-0023): person add, rename, archive; people.

#include <chrono>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cli/command_table.h"
#include "cli/commands/command_helpers.h"
#include "cli/commands/commands.h"
#include "cli/context.h"
#include "core/account.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/person.h"
#include "core/services/conversion_service.h"
#include "core/strong_id.h"

namespace mymoney::cli::commands {
namespace {

// What you are owed, or owe, per currency; both totals are positive.
struct DebtTotals {
  std::map<core::CurrencyCode, core::Money> owed_to_you;
  std::map<core::CurrencyCode, core::Money> you_owe;
};

void AddTo(std::map<core::CurrencyCode, core::Money>& totals,
           const core::Money& amount) {
  if (auto [total, inserted] = totals.try_emplace(amount.currency(), amount);
      !inserted) {
    total->second += amount;
  }
}

// "60.00 EUR, 5.00 USD", and with --in " (≈ 65.00 EUR)". Amounts without a
// rate are named in `missing`.
core::Result<std::string> TotalText(
    const Context& context,
    const std::map<core::CurrencyCode, core::Money>& totals,
    std::optional<core::CurrencyCode> target, MoneyText& money,
    std::string& missing) {
  std::string text;
  std::vector<core::Money> amounts;
  for (const auto& [currency, total] : totals) {
    const core::Result<std::string> amount = money.Format(total);
    if (!amount) {
      return std::unexpected(amount.error());
    }
    text += std::format("{}{}", text.empty() ? "" : ", ", *amount);
    amounts.push_back(total);
  }
  if (!target.has_value()) {
    return text;
  }
  // Without a rate for any of them there is no total to show; the note
  // below the totals names them.
  const core::Result<core::ConvertedSum> sum =
      context.conversion_service->ConvertSum(amounts, *target, context.today);
  if (!sum) {
    return std::unexpected(sum.error());
  }
  for (const core::Money& amount : sum->unconverted) {
    const core::Result<std::string> unconverted = money.Format(amount);
    if (!unconverted) {
      return std::unexpected(unconverted.error());
    }
    missing += std::format("{}{}", missing.empty() ? "" : ", ", *unconverted);
  }
  if (sum->unconverted.size() == amounts.size()) {
    return text;
  }
  return money.Format(sum->total).transform([&](const std::string& converted) {
    return std::format("{} (≈ {})", text, converted);
  });
}

// The totals lines below the table of `people`.
core::Result<std::string> TotalsText(const Context& context,
                                     const DebtTotals& totals,
                                     std::optional<core::CurrencyCode> target,
                                     MoneyText& money) {
  if (totals.owed_to_you.empty() && totals.you_owe.empty()) {
    return std::string("No debts.\n");
  }
  std::string text;
  std::string missing;
  for (const auto& [label, part] : {
           std::pair{"Owed to you", &totals.owed_to_you},
           std::pair{"You owe", &totals.you_owe},
       }) {
    if (part->empty()) {
      continue;
    }
    const core::Result<std::string> line =
        TotalText(context, *part, target, money, missing);
    if (!line) {
      return std::unexpected(line.error());
    }
    text += std::format("{}: {}\n", label, *line);
  }
  if (!missing.empty() && target.has_value()) {
    text += std::format("Not in the ≈ totals (no exchange rate to {}): {}\n",
                        target->code(), missing);
  }
  return text;
}

// The rows of one person: "Anna  owes you  30.00 EUR" for each non-zero
// debt, the name on the first row only; "no debts" if there is none. The
// amounts are added to `totals`.
core::Status AddPersonRows(const Context& context, const core::Person& person,
                           const std::vector<core::Account>& debts,
                           MoneyText& money, TextTable& table,
                           DebtTotals& totals) {
  std::string name = person.name;
  for (const core::Account& account : debts) {
    if (account.person_id != person.id) {
      continue;
    }
    const core::Result<core::Money> balance =
        context.balance_service->GetBalance(account.id, std::nullopt);
    if (!balance) {
      return std::unexpected(balance.error());
    }
    if (balance->minor_units() == 0) {
      continue;
    }
    const bool owes_you = balance->minor_units() > 0;
    const core::Money amount = owes_you ? *balance : -*balance;
    const core::Result<std::string> text = money.Format(amount);
    if (!text) {
      return std::unexpected(text.error());
    }
    table.AddRow({
        std::exchange(name, std::string()),
        owes_you ? "owes you" : "you owe",
        *text,
    });
    AddTo(owes_you ? totals.owed_to_you : totals.you_owe, amount);
  }
  if (!name.empty()) {
    table.AddRow({std::move(name), "no debts", ""});
  }
  return {};
}

}  // namespace

// NOLINTNEXTLINE(misc-const-correctness): every handler has the Handler type.
core::Result<std::string> PersonAdd(Context& context, const CommandCall& call) {
  return context.person_service->Create(call.arguments.front())
      .transform([](const core::Person& person) {
        return std::format("Added person '{}'.\n", person.name);
      });
}

core::Result<std::string> PersonRename(Context& context,
                                       const CommandCall& call) {
  return context.persons->GetByName(call.arguments.at(0))
      .and_then([&](const core::Person& person) {
        return context.person_service->Rename(person.id, call.arguments.at(1));
      })
      .transform([&](const core::Person& person) {
        return std::format("Renamed person '{}' to '{}'.\n",
                           call.arguments.at(0), person.name);
      });
}

core::Result<std::string> PersonArchive(Context& context,
                                        const CommandCall& call) {
  return context.persons->GetByName(call.arguments.front())
      .and_then([&](const core::Person& person) {
        return context.person_service->Archive(person.id).transform([&] {
          return std::format("Archived person '{}'.\n", person.name);
        });
      });
}

// people [--in CODE]: each active person with their non-zero debts, then
// what you are owed and what you owe in total.
// NOLINTNEXTLINE(misc-const-correctness): every handler has the Handler type.
core::Result<std::string> People(Context& context, const CommandCall& call) {
  const core::Result<std::optional<core::CurrencyCode>> target =
      TargetCurrency(context, call);
  if (!target) {
    return std::unexpected(target.error());
  }
  const core::Result<std::vector<core::Person>> persons =
      context.persons->List();
  if (!persons) {
    return std::unexpected(persons.error());
  }
  const core::Result<std::vector<core::Account>> debts =
      context.accounts->ListDebtAccounts();
  if (!debts) {
    return std::unexpected(debts.error());
  }

  TextTable table({
      TextTable::Align::kLeft,
      TextTable::Align::kLeft,
      TextTable::Align::kRight,
  });
  MoneyText money(context.currencies);
  DebtTotals totals;
  bool anyone = false;
  for (const core::Person& person : *persons) {
    if (person.archived) {
      continue;  // archived people have no debts
    }
    anyone = true;
    if (core::Status status =
            AddPersonRows(context, person, *debts, money, table, totals);
        !status) {
      return std::unexpected(std::move(status).error());
    }
  }
  if (!anyone) {
    return std::string("No people yet. Add one with 'person add'.\n");
  }
  return TotalsText(context, totals, *target, money)
      .transform(
          [&](const std::string& lines) { return table.Render() + lines; });
}

}  // namespace mymoney::cli::commands

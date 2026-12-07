// Commands that record operations: expense, income, transfer.

#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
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
#include "core/category.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/rate_ratio.h"
#include "core/services/balance_service.h"

namespace mymoney::cli::commands {
namespace {

// A group cannot have operations (ADR-0015). OperationService refuses it too;
// this message also tells the user which categories to use instead.
core::Status CheckNotAGroup(Context& context, const core::Category& category) {
  if (!category.is_group) {
    return {};
  }
  return context.categories->List().and_then(
      [&](const std::vector<core::Category>& categories) -> core::Status {
        std::string names;
        for (const core::Category& child : categories) {
          if (child.parent_id == category.id) {
            names += names.empty() ? child.name : ", " + child.name;
          }
        }
        if (names.empty()) {
          return core::MakeError(
              core::ErrorCode::kRuleViolation,
              std::format("'{0}' is a group without categories; add one "
                          "with 'category add <name> --group \"{0}\"'",
                          category.name));
        }
        return core::MakeError(
            core::ErrorCode::kRuleViolation,
            std::format("'{}' is a group; use one of its categories: {}",
                        category.name, names));
      });
}

// Saves `draft` and returns one line for each account it takes below zero
// (ADR-0021). The check runs first, against the balances without the draft;
// a warning does not stop the save, so scripts and the import go on.
core::Result<std::string> PostAndWarn(const Context& context, MoneyText& money,
                                      const core::OperationDraft& draft) {
  const core::Result<std::vector<core::BalanceWarning>> warnings =
      context.balance_service->CheckDraft(draft);
  if (!warnings) {
    return std::unexpected(warnings.error());
  }
  if (const core::Result<core::Operation> posted =
          context.operation_service->Post(draft);
      !posted) {
    return std::unexpected(posted.error());
  }
  std::string text;
  for (const core::BalanceWarning& warning : *warnings) {
    const core::Result<std::string> lowest = money.Format(warning.lowest);
    if (!lowest) {
      return std::unexpected(lowest.error());
    }
    text += std::format("Warning: '{}' goes below zero: {} on {}.\n",
                        warning.account.name, *lowest,
                        core::FormatDate(warning.date));
  }
  return text;
}

// expense and income: <account> <category> <amount> [--date] [--comment].
core::Result<std::string> AddSingleMovement(Context& context,
                                            const CommandCall& call,
                                            core::OperationType type) {
  const core::Result<core::Account> account =
      context.accounts->GetByName(call.arguments.at(0));
  if (!account) {
    return std::unexpected(account.error());
  }
  const core::Result<core::Category> category =
      context.categories->GetByName(call.arguments.at(1));
  if (!category) {
    return std::unexpected(category.error());
  }
  if (core::Status status = CheckNotAGroup(context, *category); !status) {
    return std::unexpected(std::move(status).error());
  }
  MoneyText money(context.currencies);
  const core::Result<core::Money> amount =
      money.Parse(call.arguments.at(2), account->currency);
  if (!amount) {
    return std::unexpected(amount.error());
  }
  const core::Result<std::chrono::year_month_day> date =
      DateOption(call, "date", context.today);
  if (!date) {
    return std::unexpected(date.error());
  }
  std::string comment(call.Option("comment").value_or(""));

  const bool expense = type == core::OperationType::kExpense;
  core::Result<core::OperationDraft> draft =
      expense ? core::OperationDraft::Expense(*date, account->id, category->id,
                                              *amount, std::move(comment))
              : core::OperationDraft::Income(*date, account->id, category->id,
                                             *amount, std::move(comment));
  return draft
      .and_then([&](const core::OperationDraft& valid) {
        return PostAndWarn(context, money, valid);
      })
      .and_then([&](const std::string& warnings) {
        return money.Format(*amount).transform(
            [&](const std::string& amount_text) {
              return std::format("Added {}: {} {} '{}' ({}) on {}.\n",
                                 expense ? "expense" : "income", amount_text,
                                 expense ? "from" : "to", account->name,
                                 category->name, core::FormatDate(*date)) +
                     warnings;
            });
      });
}

// The amount received for `amount_out` at the rate typed with --rate:
// 1 <from currency> = rate <to currency>, rounded half away from zero to the
// target currency's minor units (ADR-0021).
core::Result<core::Money> AmountAtRate(MoneyText& money, std::string_view text,
                                       const core::Money& amount_out,
                                       core::CurrencyCode to) {
  const std::optional<core::RateRatio> rate = core::ParseRateRatio(text);
  if (!rate) {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        std::format("'{}' is not a rate: give a number above zero with at "
                    "most 8 decimals, e.g. 1.0842",
                    text));
  }
  const core::Result<int> from_digits = money.Digits(amount_out.currency());
  if (!from_digits) {
    return std::unexpected(from_digits.error());
  }
  const core::Result<int> to_digits = money.Digits(to);
  if (!to_digits) {
    return std::unexpected(to_digits.error());
  }
  const std::optional<std::int64_t> amount_in = core::ApplyRate(
      amount_out.minor_units(), *rate, *from_digits, *to_digits);
  if (!amount_in) {
    return core::MakeError(core::ErrorCode::kInvalidArgument,
                           std::format("the received amount at the rate {} "
                                       "is too large",
                                       text));
  }
  return core::Money(*amount_in, to);
}

// The received amount of a transfer. Between currencies it is independent
// (ADR-0006): given with --amount-in, or calculated with --rate (ADR-0021).
// In one currency it is the amount sent.
core::Result<core::Money> ReceivedAmount(MoneyText& money,
                                         const CommandCall& call,
                                         const core::Account& from,
                                         const core::Account& to,
                                         const core::Money& amount_out) {
  const std::optional<std::string_view> amount_in = call.Option("amount-in");
  const std::optional<std::string_view> rate = call.Option("rate");
  if (amount_in && rate) {
    return core::MakeError(core::ErrorCode::kInvalidArgument,
                           "give either --amount-in or --rate, not both");
  }
  if (amount_in) {
    return money.Parse(*amount_in, to.currency);
  }
  if (from.currency == to.currency) {
    if (rate) {
      return core::MakeError(
          core::ErrorCode::kInvalidArgument,
          std::format("'{}' and '{}' are both in {}: --rate is only for "
                      "transfers between currencies",
                      from.name, to.name, to.currency.code()));
    }
    return amount_out;
  }
  if (rate) {
    return AmountAtRate(money, *rate, amount_out, to.currency);
  }
  return core::MakeError(
      core::ErrorCode::kInvalidArgument,
      std::format("'{}' is in {} and '{}' in {}: give the received amount "
                  "with --amount-in or the rate with --rate",
                  from.name, from.currency.code(), to.name,
                  to.currency.code()));
}

}  // namespace

core::Result<std::string> Expense(Context& context, const CommandCall& call) {
  return AddSingleMovement(context, call, core::OperationType::kExpense);
}

core::Result<std::string> Income(Context& context, const CommandCall& call) {
  return AddSingleMovement(context, call, core::OperationType::kIncome);
}

// transfer <from> <to> <amount> [--amount-in AMOUNT | --rate X] [--date]
// [--comment]
core::Result<std::string> Transfer(Context& context, const CommandCall& call) {
  const core::Result<core::Account> from =
      context.accounts->GetByName(call.arguments.at(0));
  if (!from) {
    return std::unexpected(from.error());
  }
  const core::Result<core::Account> to =
      context.accounts->GetByName(call.arguments.at(1));
  if (!to) {
    return std::unexpected(to.error());
  }
  MoneyText money(context.currencies);
  const core::Result<core::Money> amount_out =
      money.Parse(call.arguments.at(2), from->currency);
  if (!amount_out) {
    return std::unexpected(amount_out.error());
  }

  const core::Result<core::Money> amount_in =
      ReceivedAmount(money, call, *from, *to, *amount_out);
  if (!amount_in) {
    return std::unexpected(amount_in.error());
  }
  const core::Result<std::chrono::year_month_day> date =
      DateOption(call, "date", context.today);
  if (!date) {
    return std::unexpected(date.error());
  }

  return core::OperationDraft::Transfer(
             *date, from->id, *amount_out, to->id, *amount_in,
             std::string(call.Option("comment").value_or("")))
      .and_then([&](const core::OperationDraft& valid) {
        return PostAndWarn(context, money, valid);
      })
      .and_then([&](const std::string& warnings) -> core::Result<std::string> {
        const core::Result<std::string> out_text = money.Format(*amount_out);
        if (!out_text) {
          return std::unexpected(out_text.error());
        }
        const core::Result<std::string> in_text = money.Format(*amount_in);
        if (!in_text) {
          return std::unexpected(in_text.error());
        }
        // The received amount is shown only when it is in another currency.
        const std::string received =
            amount_in->currency() == amount_out->currency()
                ? std::string()
                : std::format(" ({})", *in_text);
        return std::format("Added transfer: {} from '{}' to '{}'{} on {}.\n",
                           *out_text, from->name, to->name, received,
                           core::FormatDate(*date)) +
               warnings;
      });
}

}  // namespace mymoney::cli::commands

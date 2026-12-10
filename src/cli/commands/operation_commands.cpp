// Commands that record operations: expense, income, transfer, refund.

#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "cli/command_table.h"
#include "cli/commands/command_helpers.h"
#include "cli/commands/commands.h"
#include "cli/context.h"
#include "core/account.h"
#include "core/category.h"
#include "core/check.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/rate_ratio.h"
#include "core/repositories/operation_repository.h"
#include "core/services/balance_service.h"
#include "core/services/refund_service.h"
#include "core/strong_id.h"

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

// The line of an over-refund warning (ADR-0022).
core::Result<std::string> RefundWarningText(
    MoneyText& money, const core::RefundWarning& warning) {
  const core::Result<std::string> refunded = money.Format(warning.refunded);
  if (!refunded) {
    return std::unexpected(refunded.error());
  }
  return money.Format(-warning.expense.draft.movements().front().amount)
      .transform([&](const std::string& spent) {
        return std::format(
            "Warning: the refunds of expense #{} add up to {}, more than the "
            "expense ({}).\n",
            warning.expense.id.value(), *refunded, spent);
      });
}

// What PostAndWarn saved: the new operation's id, " [Rome, Trip]" for its
// labels (or ""), and the warning lines.
struct Posted {
  core::OperationId id;
  std::string labels;
  std::string warnings;
};

// A draft with its labels, and how the "Added" line names them.
struct Labeled {
  core::OperationDraft draft;
  std::string text;  // " [Rome, Trip]" or ""
};

// `draft` with the labels in `inherited` (a refund's expense's, ADR-0024)
// and those given with --label.
core::Result<Labeled> WithLabels(const Context& context,
                                 const CommandCall& call,
                                 const core::OperationDraft& draft,
                                 const std::vector<core::LabelId>& inherited) {
  const core::Result<std::vector<core::Label>> given =
      LabelOptions(context, call);
  if (!given) {
    return std::unexpected(given.error());
  }
  std::vector<core::LabelId> ids;
  // A new operation gets no archived label (ADR-0024): a refund does not
  // inherit one.
  for (const core::LabelId id : inherited) {
    const core::Result<core::Label> label = context.labels->Get(id);
    if (!label) {
      return std::unexpected(label.error());
    }
    if (!label->archived) {
      ids.push_back(id);
    }
  }
  for (const core::Label& label : *given) {
    ids.push_back(label.id);
  }
  Labeled labeled{.draft = draft, .text = {}};
  labeled.draft.SetLabels(std::move(ids));
  std::vector<std::string> names;
  for (const core::LabelId id : labeled.draft.labels()) {
    const core::Result<core::Label> label = context.labels->Get(id);
    if (!label) {
      return std::unexpected(label.error());
    }
    names.push_back(label->name);
  }
  if (!names.empty()) {
    labeled.text = " " + LabelsText(std::move(names));
  }
  return labeled;
}

// Saves `unlabeled` with its labels (WithLabels) and returns its id with one
// warning line for each account it takes below zero (ADR-0021) and for an
// expense whose refunds it makes larger than the expense (ADR-0022). The
// checks run first, against the data without the draft; a warning does not
// stop the save, so scripts and the import go on.
core::Result<Posted> PostAndWarn(
    const Context& context, const CommandCall& call, MoneyText& money,
    const core::OperationDraft& unlabeled,
    const std::vector<core::LabelId>& inherited_labels = {}) {
  const core::Result<Labeled> labeled =
      WithLabels(context, call, unlabeled, inherited_labels);
  if (!labeled) {
    return std::unexpected(labeled.error());
  }
  const core::OperationDraft& draft = labeled->draft;
  const core::Result<std::vector<core::BalanceWarning>> warnings =
      context.balance_service->CheckDraft(draft);
  if (!warnings) {
    return std::unexpected(warnings.error());
  }
  const core::Result<std::optional<core::RefundWarning>> refund_warning =
      context.refund_service->CheckDraft(draft);
  if (!refund_warning) {
    return std::unexpected(refund_warning.error());
  }
  const core::Result<core::Operation> posted =
      context.operation_service->Post(draft);
  if (!posted) {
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
  if (const std::optional<core::RefundWarning>& warning = *refund_warning;
      warning.has_value()) {
    const core::Result<std::string> line = RefundWarningText(money, *warning);
    if (!line) {
      return std::unexpected(line.error());
    }
    text += *line;
  }
  return Posted{
      .id = posted->id,
      .labels = labeled->text,
      .warnings = std::move(text),
  };
}

core::Result<core::OperationDraft> SingleMovementDraft(
    core::OperationType type, std::chrono::year_month_day date,
    const core::Account& account, const core::Category& category,
    const core::Money& amount, std::string comment,
    std::vector<core::Share> shares) {
  switch (type) {
    case core::OperationType::kExpense:
      return core::OperationDraft::Expense(date, account.id, category.id,
                                           amount, std::move(comment),
                                           std::move(shares));
    case core::OperationType::kIncome:
      return core::OperationDraft::Income(date, account.id, category.id, amount,
                                          std::move(comment));
    case core::OperationType::kRefund:
      return core::OperationDraft::Refund(date, account.id, category.id, amount,
                                          std::move(comment), std::nullopt);
    case core::OperationType::kTransfer:
      break;
  }
  core::CheckFailed("not a single-movement type",
                    std::source_location::current());
}

// A person named in --share or --split, with or without the '@' of
// transfers, and their debt account in `currency` (created if needed).
core::Result<core::Account> ShareAccount(Context& context,
                                         std::string_view name,
                                         core::CurrencyCode currency,
                                         AccountNames& names) {
  if (name.starts_with('@')) {
    name.remove_prefix(1);
  }
  return context.persons->GetByName(name).and_then(
      [&](const core::Person& person) {
        return context.debt_service->DebtAccount(person.id, currency)
            .transform([&](core::Account account) {
              names.persons.insert_or_assign(account.id, person.name);
              return account;
            });
      });
}

// The names in --split "Anna, Boris": split at commas, spaces trimmed.
std::vector<std::string_view> SplitNames(std::string_view text) {
  std::vector<std::string_view> names;
  for (const auto part : std::views::split(text, ',')) {
    std::string_view name(part.begin(), part.end());
    while (name.starts_with(' ')) {
      name.remove_prefix(1);
    }
    while (name.ends_with(' ')) {
      name.remove_suffix(1);
    }
    names.push_back(name);
  }
  return names;
}

// The shares of a joint expense (ADR-0023): --share NAME=AMOUNT (repeated)
// or --split NAME,NAME (equal parts, the rest is yours). Empty for a plain
// expense. `names` gets the people's names for the note.
core::Result<std::vector<core::Share>> ParseShares(Context& context,
                                                   const CommandCall& call,
                                                   const core::Money& total,
                                                   MoneyText& money,
                                                   AccountNames& names) {
  const std::vector<std::string_view> given = call.OptionValues("share");
  const std::optional<std::string_view> split = call.Option("split");
  if (!given.empty() && split.has_value()) {
    return core::MakeError(core::ErrorCode::kInvalidArgument,
                           "give either --share or --split, not both");
  }
  std::vector<core::Share> shares;
  for (const std::string_view share : given) {
    const std::size_t equals = share.rfind('=');
    if (equals == std::string_view::npos) {
      return core::MakeError(
          core::ErrorCode::kInvalidArgument,
          std::format("--share '{}' needs NAME=AMOUNT, e.g. --share Anna=30",
                      share));
    }
    const core::Result<core::Money> amount =
        money.Parse(share.substr(equals + 1), total.currency());
    if (!amount) {
      return std::unexpected(amount.error());
    }
    const core::Result<core::Account> account =
        ShareAccount(context, share.substr(0, equals), total.currency(), names);
    if (!account) {
      return std::unexpected(account.error());
    }
    shares.push_back({.account_id = account->id, .amount = *amount});
  }
  if (split.has_value()) {
    const std::vector<std::string_view> people = SplitNames(*split);
    const core::Money each =
        core::EqualShare(total, static_cast<int>(people.size()));
    for (const std::string_view name : people) {
      const core::Result<core::Account> account =
          ShareAccount(context, name, total.currency(), names);
      if (!account) {
        return std::unexpected(account.error());
      }
      shares.push_back({.account_id = account->id, .amount = each});
    }
  }
  return shares;
}

// expense, income and refund without --of: <account> <category> <amount>
// [--date] [--comment]; an expense also [--share]... or [--split].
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
  const bool expense = type == core::OperationType::kExpense;
  AccountNames names;
  const core::Result<std::vector<core::Share>> shares =
      expense ? ParseShares(context, call, *amount, money, names)
              : core::Result<std::vector<core::Share>>();
  if (!shares) {
    return std::unexpected(shares.error());
  }
  const core::Result<core::OperationDraft> draft = SingleMovementDraft(
      type, *date, *account, *category, *amount,
      std::string(call.Option("comment").value_or("")), *shares);
  if (!draft) {
    return std::unexpected(draft.error());
  }
  const core::Result<std::string> note = SharesNote(*draft, names, money);
  if (!note) {
    return std::unexpected(note.error());
  }
  return PostAndWarn(context, call, money, *draft)
      .and_then([&](const Posted& posted) {
        return money.Format(*amount).transform(
            [&](const std::string& amount_text) {
              return std::format(
                         "Added {} #{}: {} {} '{}' ({}) on {}{}{}.\n",
                         OperationTypeName(type), posted.id.value(),
                         amount_text, expense ? "from" : "to", account->name,
                         category->name, core::FormatDate(*date),
                         note->empty() ? "" : "; " + *note, posted.labels) +
                     posted.warnings;
            });
      });
}

// "#7" or "7": the id of an operation, as the journal shows it.
core::Result<core::OperationId> ParseOperationId(std::string_view text) {
  std::string_view digits = text;
  if (digits.starts_with('#')) {
    digits.remove_prefix(1);
  }
  const char* const first = std::to_address(digits.begin());
  const char* const last = std::to_address(digits.end());
  core::OperationId::ValueType value = 0;
  const auto [end, error] = std::from_chars(first, last, value);
  if (digits.empty() || error != std::errc() || end != last || value <= 0) {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        std::format("'{}' is not an operation id: give the number the "
                    "journal shows, e.g. 12 or #12",
                    text));
  }
  return core::OperationId(value);
}

// What is not refunded yet of `expense`, in its currency.
core::Result<core::Money> NotRefundedYet(const Context& context,
                                         const core::Operation& expense) {
  const core::Money spent = -expense.draft.movements().front().amount;
  return context.operations->SumRefunds({expense.id})
      .and_then([&](const std::vector<core::RefundedTotal>& totals)
                    -> core::Result<core::Money> {
        const std::int64_t refunded =
            totals.empty() ? 0 : totals.front().minor_units;
        if (refunded >= spent.minor_units()) {
          return core::MakeError(
              core::ErrorCode::kRuleViolation,
              std::format("expense #{} is refunded in full already; give the "
                          "amount to refund more",
                          expense.id.value()));
        }
        return core::Money(spent.minor_units() - refunded, spent.currency());
      });
}

// The account of `refund --of`: --account, or the expense's own.
core::Result<core::Account> RefundAccount(const Context& context,
                                          const CommandCall& call,
                                          const core::Operation& expense) {
  if (const std::optional<std::string_view> name = call.Option("account")) {
    return context.accounts->GetByName(*name);
  }
  return context.accounts->Get(expense.draft.movements().front().account_id);
}

// refund --of <id> [<amount>] [--account NAME] [--date] [--comment]
// (ADR-0022): the category is the expense's, the amount by default what is
// not refunded yet.
core::Result<std::string> AddLinkedRefund(Context& context,
                                          const CommandCall& call,
                                          std::string_view of) {
  if (call.arguments.size() > 1) {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        "'refund --of' takes one argument at most: the amount; the "
        "category is the expense's, the account goes with --account");
  }
  const core::Result<core::Operation> expense = ParseOperationId(of).and_then(
      [&](core::OperationId id) { return context.operations->Get(id); });
  if (!expense) {
    return std::unexpected(expense.error());
  }
  const core::Movement& spent = expense->draft.movements().front();
  const std::optional<core::CategoryId> category_id = spent.category_id;
  if (expense->draft.type() != core::OperationType::kExpense ||
      !category_id.has_value()) {
    return core::MakeError(
        core::ErrorCode::kRuleViolation,
        std::format("operation #{} is not an expense; only expenses can be "
                    "refunded",
                    expense->id.value()));
  }
  const core::Result<core::Category> category =
      context.categories->Get(*category_id);
  if (!category) {
    return std::unexpected(category.error());
  }
  const core::Result<core::Account> account =
      RefundAccount(context, call, *expense);
  if (!account) {
    return std::unexpected(account.error());
  }
  MoneyText money(context.currencies);
  const core::Result<core::Money> amount =
      call.arguments.empty()
          ? NotRefundedYet(context, *expense)
          : money.Parse(call.arguments.front(), account->currency);
  if (!amount) {
    return std::unexpected(amount.error());
  }
  const core::Result<std::chrono::year_month_day> date =
      DateOption(call, "date", context.today);
  if (!date) {
    return std::unexpected(date.error());
  }

  return core::OperationDraft::Refund(
             *date, account->id, category->id, *amount,
             std::string(call.Option("comment").value_or("")), expense->id)
      .and_then([&](const core::OperationDraft& valid) {
        // Its labels start as the expense's (ADR-0024).
        return PostAndWarn(context, call, money, valid,
                           expense->draft.labels());
      })
      .and_then([&](const Posted& posted) {
        return money.Format(*amount).transform(
            [&](const std::string& amount_text) {
              return std::format(
                         "Added refund #{} of expense #{}: {} to '{}' ({}) "
                         "on {}{}.\n",
                         posted.id.value(), expense->id.value(), amount_text,
                         account->name, category->name, core::FormatDate(*date),
                         posted.labels) +
                     posted.warnings;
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

// One side of a transfer: the account and how the CLI names it.
struct Side {
  core::Account account;
  std::string label;
};

// A transfer side: your account by name, or a person's debt account
// (ADR-0023): "@Anna:USD", or "@Anna" in `other` - the other side's
// currency. The debt account is created if needed.
core::Result<Side> TransferSide(Context& context, std::string_view text,
                                std::optional<core::CurrencyCode> other) {
  const std::optional<PersonRef> person = ParsePersonRef(text);
  if (!person.has_value()) {
    return context.accounts->GetByName(text).transform(
        [](core::Account account) {
          std::string label = account.name;
          return Side{.account = std::move(account), .label = std::move(label)};
        });
  }
  const std::optional<core::CurrencyCode> currency =
      person->currency.has_value() ? person->currency : other;
  if (!currency.has_value()) {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        std::format("give the currency of the debt: @{}:CODE", person->name));
  }
  return context.persons->GetByName(person->name)
      .and_then([&](const core::Person& found) {
        return context.debt_service->DebtAccount(found.id, *currency);
      })
      .and_then([&](core::Account account) {
        return AccountLabel(context, account).transform([&](std::string label) {
          return Side{.account = std::move(account), .label = std::move(label)};
        });
      });
}

// Both sides of a transfer. "@Anna" takes the other side's currency, so
// that side is looked up first.
core::Result<std::pair<Side, Side>> TransferSides(Context& context,
                                                  std::string_view from_text,
                                                  std::string_view to_text) {
  const std::optional<PersonRef> from_person = ParsePersonRef(from_text);
  const bool from_first =
      !from_person.has_value() || from_person->currency.has_value();
  if (from_first) {
    return TransferSide(context, from_text, std::nullopt)
        .and_then([&](Side from) {
          return TransferSide(context, to_text, from.account.currency)
              .transform([&](Side to) {
                return std::pair{std::move(from), std::move(to)};
              });
        });
  }
  return TransferSide(context, to_text, std::nullopt).and_then([&](Side to) {
    return TransferSide(context, from_text, to.account.currency)
        .transform([&](Side from) {
          return std::pair{std::move(from), std::move(to)};
        });
  });
}

// The received amount of a transfer. Between currencies it is independent
// (ADR-0006): given with --amount-in, or calculated with --rate (ADR-0021).
// In one currency it is the amount sent.
core::Result<core::Money> ReceivedAmount(MoneyText& money,
                                         const CommandCall& call,
                                         const Side& from_side,
                                         const Side& to_side,
                                         const core::Money& amount_out) {
  const core::Account& from = from_side.account;
  const core::Account& to = to_side.account;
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
                      from_side.label, to_side.label, to.currency.code()));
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
                  from_side.label, from.currency.code(), to_side.label,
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
// [--comment]; a side may be a person: @Anna or @Anna:USD (ADR-0023).
core::Result<std::string> Transfer(Context& context, const CommandCall& call) {
  const core::Result<std::pair<Side, Side>> sides =
      TransferSides(context, call.arguments.at(0), call.arguments.at(1));
  if (!sides) {
    return std::unexpected(sides.error());
  }
  const core::Account* const from = &sides->first.account;
  const core::Account* const to = &sides->second.account;
  MoneyText money(context.currencies);
  const core::Result<core::Money> amount_out =
      money.Parse(call.arguments.at(2), from->currency);
  if (!amount_out) {
    return std::unexpected(amount_out.error());
  }

  const core::Result<core::Money> amount_in =
      ReceivedAmount(money, call, sides->first, sides->second, *amount_out);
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
        return PostAndWarn(context, call, money, valid);
      })
      .and_then([&](const Posted& posted) -> core::Result<std::string> {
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
        return std::format(
                   "Added transfer #{}: {} from '{}' to '{}'{} on {}{}.\n",
                   posted.id.value(), *out_text, sides->first.label,
                   sides->second.label, received, core::FormatDate(*date),
                   posted.labels) +
               posted.warnings;
      });
}

// refund <account> <category> <amount>, or refund --of <id> [<amount>]
// [--account NAME]; both with [--date] [--comment] (ADR-0022).
core::Result<std::string> Refund(Context& context, const CommandCall& call) {
  if (const std::optional<std::string_view> of = call.Option("of")) {
    return AddLinkedRefund(context, call, *of);
  }
  if (call.Option("account").has_value()) {
    return core::MakeError(core::ErrorCode::kInvalidArgument,
                           "--account is for 'refund --of'; without --of, "
                           "the account is the first argument");
  }
  if (call.arguments.size() != 3) {
    return core::MakeError(core::ErrorCode::kInvalidArgument,
                           "'refund' needs <account> <category> <amount>, or "
                           "--of <id> for a refund of an expense");
  }
  return AddSingleMovement(context, call, core::OperationType::kRefund);
}

}  // namespace mymoney::cli::commands

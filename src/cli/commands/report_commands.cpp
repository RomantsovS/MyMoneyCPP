// Read-only commands: journal, report, balance.

#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cli/command_table.h"
#include "cli/commands/command_helpers.h"
#include "cli/commands/commands.h"
#include "cli/context.h"
#include "core/account.h"
#include "core/amount_text.h"
#include "core/category.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/repositories/operation_repository.h"
#include "core/services/conversion_service.h"
#include "core/services/report_service.h"
#include "core/strong_id.h"

namespace mymoney::cli::commands {
namespace {

// Names for the ids an operation refers to.
struct Names {
  AccountNames accounts;  // people's debt accounts too (ADR-0023)
  std::map<core::CategoryId, std::string> categories;
  std::map<core::LabelId, std::string> labels;  // archived too (ADR-0024)
};

core::Result<Names> LoadNames(Context& context) {
  Names names;
  return LoadAccountNames(context)
      .and_then([&](AccountNames accounts) {
        names.accounts = std::move(accounts);
        return context.categories->List();
      })
      .and_then([&](const std::vector<core::Category>& categories) {
        for (const core::Category& category : categories) {
          names.categories.emplace(category.id, category.name);
        }
        return context.labels->List();
      })
      .transform([&](const std::vector<core::Label>& labels) {
        for (const core::Label& label : labels) {
          names.labels.emplace(label.id, label.name);
        }
        return std::move(names);
      });
}

// The refunded total of each expense in `operations` that has refunds.
using RefundedTotals = std::map<core::OperationId, std::int64_t>;

core::Result<RefundedTotals> LoadRefundedTotals(
    const Context& context, const std::vector<core::Operation>& operations) {
  std::vector<core::OperationId> expenses;
  for (const core::Operation& operation : operations) {
    if (operation.draft.type() == core::OperationType::kExpense) {
      expenses.push_back(operation.id);
    }
  }
  return context.operations->SumRefunds(expenses).transform(
      [](const std::vector<core::RefundedTotal>& totals) {
        RefundedTotals result;
        for (const core::RefundedTotal& total : totals) {
          result.emplace(total.expense_id, total.minor_units);
        }
        return result;
      });
}

// The note of a journal row (ADR-0022): "refunded 90.00 of 100.00" for an
// expense with refunds, "refund of #7" for a linked refund.
core::Result<std::string> RefundNote(const core::Operation& operation,
                                     const RefundedTotals& refunded,
                                     MoneyText& money) {
  const core::OperationDraft& draft = operation.draft;
  if (const std::optional<core::OperationId> expense = draft.refund_of();
      expense.has_value()) {
    return std::format("refund of #{}", expense->value());
  }
  const auto total = refunded.find(operation.id);
  if (total == refunded.end()) {
    return std::string();
  }
  const core::Money spent = -draft.movements().front().amount;
  return money.Digits(spent.currency()).transform([&](int digits) {
    return std::format(
        "refunded {} of {}{}", core::FormatAmount(total->second, digits),
        core::FormatAmount(spent.minor_units(), digits),
        total->second > spent.minor_units() ? ", more than spent" : "");
  });
}

// The amount column: "-12.50 EUR", "+10.00 EUR" for a refund (ADR-0022), and
// for a transfer "100.00 EUR" or "100.00 EUR → 108.50 USD".
core::Result<std::string> AmountText(const core::OperationDraft& draft,
                                     MoneyText& money) {
  const core::Movement& first = draft.movements().front();
  switch (draft.type()) {
    case core::OperationType::kExpense:
    case core::OperationType::kIncome:
      return money.Format(first.amount);
    case core::OperationType::kRefund:
      return money.Format(first.amount)
          .transform([](const std::string& amount) { return "+" + amount; });
    case core::OperationType::kTransfer:
      break;
  }
  const core::Movement& second = draft.movements().back();
  return money.Format(-first.amount)
      .and_then([&](const std::string& out) -> core::Result<std::string> {
        if (first.amount.currency() == second.amount.currency()) {
          return out;
        }
        return money.Format(second.amount)
            .transform([&](const std::string& in) {
              return std::format("{} → {}", out, in);
            });
      });
}

// One journal row: #id, date, type, account(s) ("From → To" for a transfer),
// category, amount, note (refunds, shares, then the labels), comment.
core::Result<std::vector<std::string>> JournalRow(
    const core::Operation& operation, const Names& names,
    const RefundedTotals& refunded, MoneyText& money) {
  const core::OperationDraft& draft = operation.draft;
  const core::Movement& first = draft.movements().front();
  std::string accounts = names.accounts.labels.at(first.account_id);
  if (draft.type() == core::OperationType::kTransfer) {
    accounts = std::format(
        "{} → {}", accounts,
        names.accounts.labels.at(draft.movements().back().account_id));
  }
  const std::optional<core::CategoryId> category_id = first.category_id;
  std::string category =
      category_id.has_value() ? names.categories.at(*category_id) : "";

  const core::Result<std::string> amount = AmountText(draft, money);
  if (!amount) {
    return std::unexpected(amount.error());
  }
  // A joint expense cannot have linked refunds (ADR-0023): one note at most.
  const core::Result<std::string> shares =
      SharesNote(draft, names.accounts, money);
  if (!shares) {
    return std::unexpected(shares.error());
  }
  std::vector<std::string> label_names;
  for (const core::LabelId id : draft.labels()) {
    label_names.push_back(names.labels.at(id));
  }
  const std::string labels = LabelsText(std::move(label_names));
  return RefundNote(operation, refunded, money)
      .transform([&](std::string note) {
        if (note.empty()) {
          note = *shares;
        }
        if (!labels.empty()) {
          note += note.empty() ? labels : " " + labels;
        }
        return std::vector<std::string>{
            std::format("#{}", operation.id.value()),
            core::FormatDate(draft.date()),
            std::string(OperationTypeName(draft.type())),
            std::move(accounts),
            std::move(category),
            *amount,
            std::move(note),
            draft.comment(),
        };
      });
}

// The account filter of the journal: an account by name, a person
// ("@Anna": all their debt accounts) or one of their accounts ("@Anna:USD").
core::Status SetAccountFilter(Context& context, std::string_view text,
                              core::OperationFilter& filter) {
  const std::optional<PersonRef> ref = ParsePersonRef(text);
  if (!ref.has_value()) {
    return context.accounts->GetByName(text).transform(
        [&](const core::Account& account) { filter.account_id = account.id; });
  }
  return context.persons->GetByName(ref->name).and_then(
      [&](const core::Person& person) -> core::Status {
        if (!ref->currency.has_value()) {
          filter.person_id = person.id;
          return {};
        }
        return context.accounts->GetDebtAccount(person.id, *ref->currency)
            .transform([&](const core::Account& account) {
              filter.account_id = account.id;
            });
      });
}

// The filter of `journal` and `report`: --from, --to, --account, --label
// and --category, each optional; a command takes only those it lists.
core::Result<core::OperationFilter> FilterOptions(Context& context,
                                                  const CommandCall& call) {
  core::OperationFilter filter;
  const auto from = OptionalDateOption(call, "from");
  const auto to = OptionalDateOption(call, "to");
  if (!from || !to) {
    return std::unexpected(!from ? from.error() : to.error());
  }
  filter.from = *from;
  filter.to = *to;
  if (const std::optional<std::string_view> account = call.Option("account")) {
    if (core::Status status = SetAccountFilter(context, *account, filter);
        !status) {
      return std::unexpected(std::move(status).error());
    }
  }
  if (const std::optional<std::string_view> label = call.Option("label")) {
    const core::Result<core::Label> found = context.labels->GetByName(*label);
    if (!found) {
      return std::unexpected(found.error());
    }
    filter.label_id = found->id;
  }
  if (const std::optional<std::string_view> category =
          call.Option("category")) {
    const core::Result<core::Category> found =
        context.categories->GetByName(*category);
    if (!found) {
      return std::unexpected(found.error());
    }
    filter.category_id = found->id;
  }
  return filter;
}

}  // namespace

// journal [--from D] [--to D] [--account NAME|@NAME|@NAME:CODE]
// [--label NAME]
core::Result<std::string> Journal(Context& context, const CommandCall& call) {
  const core::Result<core::OperationFilter> filter =
      FilterOptions(context, call);
  if (!filter) {
    return std::unexpected(filter.error());
  }

  const core::Result<Names> names = LoadNames(context);
  if (!names) {
    return std::unexpected(names.error());
  }
  const core::Result<std::vector<core::Operation>> operations =
      context.operations->List(*filter);
  if (!operations) {
    return std::unexpected(operations.error());
  }
  if (operations->empty()) {
    return std::string("No operations.\n");
  }
  const core::Result<RefundedTotals> refunded =
      LoadRefundedTotals(context, *operations);
  if (!refunded) {
    return std::unexpected(refunded.error());
  }

  using Align = TextTable::Align;
  TextTable table({
      Align::kRight,  // #id
      Align::kLeft,   // date
      Align::kLeft,   // type
      Align::kLeft,   // account(s)
      Align::kLeft,   // category
      Align::kRight,  // amount
      Align::kLeft,   // note
      Align::kLeft,   // comment
  });
  MoneyText money(context.currencies);
  for (const core::Operation& operation : *operations) {
    core::Result<std::vector<std::string>> row =
        JournalRow(operation, *names, *refunded, money);
    if (!row) {
      return std::unexpected(std::move(row).error());
    }
    table.AddRow(std::move(*row));
  }
  return table.Render();
}

namespace {

// "2026-12-01 – 2026-12-31", "from 2026-12-01", "up to 2026-12-31" or
// "all time".
std::string PeriodText(const core::OperationFilter& filter) {
  if (filter.from.has_value() && filter.to.has_value()) {
    return std::format("{} – {}", core::FormatDate(*filter.from),
                       core::FormatDate(*filter.to));
  }
  if (filter.from.has_value()) {
    return "from " + core::FormatDate(*filter.from);
  }
  if (filter.to.has_value()) {
    return "up to " + core::FormatDate(*filter.to);
  }
  return "all time";
}

// The net with its sign: "+1865.00", "-20.00", "0.00".
std::string SignedAmount(const core::Money& amount, int digits) {
  const std::string text = core::FormatAmount(amount.minor_units(), digits);
  return amount.IsPositive() ? "+" + text : text;
}

// A section's lines: its title and total, then its rows indented, a group's
// categories twice as far.
void AddSection(std::string_view title, const core::ReportSection& section,
                int digits, TextTable& table) {
  if (section.rows.empty()) {
    return;
  }
  const auto amount = [&](const core::Money& money) {
    return core::FormatAmount(money.minor_units(), digits);
  };
  table.AddRow({std::string(title), amount(section.total)});
  for (const core::ReportRow& row : section.rows) {
    table.AddRow({"  " + row.category.name, amount(row.amount)});
    for (const core::CategoryAmount& category : row.categories) {
      table.AddRow({"    " + category.category.name, amount(category.amount)});
    }
  }
}

// The currency of --currency, if given; it must be a known currency.
core::Result<std::optional<core::CurrencyCode>> ReportCurrency(
    const Context& context, const CommandCall& call) {
  const std::optional<std::string_view> text = call.Option("currency");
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

// The reports of the currencies, each under its code, apart by an empty
// line.
core::Result<std::string> RenderReports(
    std::span<const core::CurrencyReport> reports, MoneyText& money) {
  std::string text;
  for (const core::CurrencyReport& report : reports) {
    const core::Result<int> digits = money.Digits(report.currency);
    if (!digits) {
      return std::unexpected(digits.error());
    }
    TextTable table({TextTable::Align::kLeft, TextTable::Align::kRight});
    AddSection("Expenses", report.expenses, *digits, table);
    AddSection("Income", report.income, *digits, table);
    table.AddRow({"Net", SignedAmount(report.net, *digits)});
    text += std::format("\n{}\n{}", report.currency.code(), table.Render());
  }
  return text;
}

}  // namespace

// report [--from D] [--to D] [--account NAME|@NAME|@NAME:CODE]
// [--category NAME] [--label NAME] [--currency CODE] (ADR-0025)
core::Result<std::string> Report(Context& context, const CommandCall& call) {
  core::Result<core::OperationFilter> filter = FilterOptions(context, call);
  if (!filter) {
    return std::unexpected(filter.error());
  }
  if (!filter->from.has_value() && !filter->to.has_value()) {
    // This month.
    const std::chrono::year_month month =
        context.today.year() / context.today.month();
    filter->from = month / std::chrono::day(1);
    filter->to = std::chrono::year_month_day(month / std::chrono::last);
  }
  const core::Result<std::optional<core::CurrencyCode>> currency =
      ReportCurrency(context, call);
  if (!currency) {
    return std::unexpected(currency.error());
  }
  core::Result<std::vector<core::CurrencyReport>> reports =
      context.report_service->Build(*filter);
  if (!reports) {
    return std::unexpected(std::move(reports).error());
  }
  if (currency->has_value()) {
    std::erase_if(*reports, [&](const core::CurrencyReport& report) {
      return report.currency != **currency;
    });
  }

  const std::string period = PeriodText(*filter) + "\n";
  if (reports->empty()) {
    return period + "No income or expenses in this period.\n";
  }
  MoneyText money(context.currencies);
  return RenderReports(*reports, money).transform([&](const std::string& text) {
    return period + text;
  });
}

namespace {

// The accounts `balance` shows: the named one (also if archived), or all
// active accounts.
core::Result<std::vector<core::Account>> AccountsToShow(
    Context& context, const CommandCall& call) {
  if (!call.arguments.empty()) {
    return context.accounts->GetByName(call.arguments.front())
        .transform([](core::Account account) {
          return std::vector<core::Account>{std::move(account)};
        });
  }
  return context.accounts->List().transform([](std::vector<core::Account> all) {
    std::erase_if(
        all, [](const core::Account& account) { return account.archived; });
    return all;
  });
}

// One "Total XXX" row per currency. Amounts in different currencies are
// only added together converted, in the "≈ Total in" row (--in).
core::Status AddTotals(const std::map<core::CurrencyCode, core::Money>& totals,
                       MoneyText& money, TextTable& table) {
  for (const auto& [currency, total] : totals) {
    const core::Result<std::string> text = money.Format(total);
    if (!text) {
      return std::unexpected(text.error());
    }
    table.AddRow({std::format("Total {}", currency.code()), *text});
  }
  return {};
}

// The "≈ Total in XXX" row: every currency's total converted with the latest
// rates on or before `on` and added up (ADR-0020). A total without a rate is
// never counted as 0: it is named in the returned note instead.
core::Result<std::string> AddConvertedTotal(
    const Context& context,
    const std::map<core::CurrencyCode, core::Money>& totals,
    core::CurrencyCode target, std::chrono::year_month_day on, MoneyText& money,
    TextTable& table) {
  const std::vector<core::Money> amounts(std::from_range,
                                         totals | std::views::values);
  const core::Result<core::ConvertedSum> sum =
      context.conversion_service->ConvertSum(amounts, target, on);
  if (!sum) {
    return std::unexpected(sum.error());
  }
  const core::Result<std::string> total = money.Format(sum->total);
  if (!total) {
    return std::unexpected(total.error());
  }
  table.AddRow({std::format("≈ Total in {}", target.code()), *total});
  std::string missing;
  for (const core::Money& amount : sum->unconverted) {
    const core::Result<std::string> text = money.Format(amount);
    if (!text) {
      return std::unexpected(text.error());
    }
    missing += std::format("{}{}", missing.empty() ? "" : ", ", *text);
  }
  if (missing.empty()) {
    return std::string();
  }
  return std::format("Not in the total (no exchange rate to {}): {}\n",
                     target.code(), missing);
}

}  // namespace

// balance [<account>] [--date D] [--in CODE]
core::Result<std::string> Balance(Context& context, const CommandCall& call) {
  const auto on = OptionalDateOption(call, "date");
  if (!on) {
    return std::unexpected(on.error());
  }
  const core::Result<std::optional<core::CurrencyCode>> target =
      TargetCurrency(context, call);
  if (!target) {
    return std::unexpected(target.error());
  }
  const core::Result<std::vector<core::Account>> accounts =
      AccountsToShow(context, call);
  if (!accounts) {
    return std::unexpected(accounts.error());
  }
  if (accounts->empty()) {
    return std::string("No accounts yet. Add one with 'account add'.\n");
  }

  TextTable table({TextTable::Align::kLeft, TextTable::Align::kRight});
  MoneyText money(context.currencies);
  std::map<core::CurrencyCode, core::Money> totals;
  for (const core::Account& account : *accounts) {
    const core::Result<core::Money> balance =
        context.balance_service->GetBalance(account.id, *on);
    const core::Result<std::string> text = balance.and_then(
        [&](const core::Money& value) { return money.Format(value); });
    if (!text) {
      return std::unexpected(text.error());
    }
    table.AddRow({account.name, *text});
    if (auto [total, inserted] =
            totals.try_emplace(balance->currency(), *balance);
        !inserted) {
      total->second += *balance;
    }
  }

  if (accounts->size() > 1) {
    if (core::Status status = AddTotals(totals, money, table); !status) {
      return std::unexpected(std::move(status).error());
    }
  }
  if (!target->has_value()) {
    return table.Render();
  }
  return AddConvertedTotal(context, totals, **target,
                           on->value_or(context.today), money, table)
      .transform(
          [&](const std::string& note) { return table.Render() + note; });
}

}  // namespace mymoney::cli::commands

#include "cli/command_table.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "cli/arguments.h"
#include "cli/commands/commands.h"
#include "cli/context.h"
#include "core/error.h"

namespace mymoney::cli {
namespace {

constexpr std::string_view kProgram = "mymoney-cli";

// Accepted by every command: --help shows its usage, --db is used by main.
constexpr std::array<std::string_view, 2> kGlobalOptions{"help", "db"};
// The options that may be given more than once (ADR-0023, ADR-0024).
constexpr std::array<std::string_view, 2> kRepeatableOptions{"share", "label"};

constexpr std::array<std::string_view, 0> kNone{};
constexpr std::array<std::string_view, 1> kDigits{"digits"};
constexpr std::array<std::string_view, 1> kCurrency{"currency"};
constexpr std::array<std::string_view, 2> kAccountAddOptions{
    "currency",
    "below-zero",
};
constexpr std::array<std::string_view, 1> kBelowZero{"below-zero"};
constexpr std::array<std::string_view, 2> kCategoryOptions{"group", "kind"};
constexpr std::array<std::string_view, 1> kKind{"kind"};
constexpr std::array<std::string_view, 3> kOperationOptions{
    "date",
    "comment",
    "label",
};
constexpr std::array<std::string_view, 5> kExpenseOptions{
    "date", "comment", "share", "split", "label",
};
constexpr std::array<std::string_view, 5> kTransferOptions{
    "date", "comment", "amount-in", "rate", "label",
};
constexpr std::array<std::string_view, 5> kRefundOptions{
    "of", "account", "date", "comment", "label",
};
constexpr std::array<std::string_view, 4> kJournalOptions{
    "from",
    "to",
    "account",
    "label",
};
constexpr std::array<std::string_view, 6> kReportOptions{
    "from", "to", "account", "category", "label", "currency",
};
constexpr std::array<std::string_view, 1> kAll{"all"};
constexpr std::array<std::string_view, 2> kBalanceOptions{"date", "in"};
constexpr std::array<std::string_view, 1> kIn{"in"};
constexpr std::array<std::string_view, 1> kRates{"rates"};
constexpr std::array<std::string_view, 3> kRateSetOptions{
    "quote",
    "units",
    "date",
};
constexpr std::array<std::string_view, 1> kQuote{"quote"};
constexpr std::array<std::string_view, 2> kImportOptions{"report", "replace"};

// clang-format off
const std::array<CommandSpec, 30> kCommands{{
    {.name = "currency add", .usage = "<CODE> --digits N",
     .description = "Add a currency, e.g. EUR with 2 decimal places",
     .min_arguments = 1, .max_arguments = 1,
     .options = kDigits, .required_options = kDigits,
     .handler = commands::CurrencyAdd},
    {.name = "currency list", .usage = "",
     .description = "List the currencies",
     .min_arguments = 0, .max_arguments = 0,
     .options = kNone, .required_options = kNone,
     .handler = commands::CurrencyList},
    {.name = "currency set", .usage = "<CODE> --rates auto|ecb|cbr|manual|off",
     .description = "Choose where the currency's exchange rates come from (auto: ECB, else CBR)",
     .min_arguments = 1, .max_arguments = 1,
     .options = kRates, .required_options = kRates,
     .handler = commands::CurrencySet},
    {.name = "rate list", .usage = "[<CODE>]",
     .description = "Show each currency's latest exchange rate, or all rates of one currency",
     .min_arguments = 0, .max_arguments = 1,
     .options = kNone, .required_options = kNone,
     .handler = commands::RateList},
    {.name = "rate set", .usage = "<CODE> <rate> --quote CODE [--units N] [--date D]",
     .description = "Enter a rate by hand: N units of CODE = rate in the quote currency",
     .min_arguments = 2, .max_arguments = 2,
     .options = kRateSetOptions, .required_options = kQuote,
     .handler = commands::RateSet},
    {.name = "rate import", .usage = "<file.xml>",
     .description = "Store the rates of a saved ECB or CBR daily feed",
     .min_arguments = 1, .max_arguments = 1,
     .options = kNone, .required_options = kNone,
     .handler = commands::RateImport},
    {.name = "account add", .usage = "<name> --currency CODE [--below-zero allowed|warn]",
     .description = "Add an account (--below-zero allowed: a credit card or loan, no warnings)",
     .min_arguments = 1, .max_arguments = 1,
     .options = kAccountAddOptions, .required_options = kCurrency,
     .handler = commands::AccountAdd},
    {.name = "account set", .usage = "<name> --below-zero allowed|warn",
     .description = "Choose whether the account may go below zero or warns when it does",
     .min_arguments = 1, .max_arguments = 1,
     .options = kBelowZero, .required_options = kBelowZero,
     .handler = commands::AccountSet},
    {.name = "account list", .usage = "",
     .description = "List the accounts",
     .min_arguments = 0, .max_arguments = 0,
     .options = kNone, .required_options = kNone,
     .handler = commands::AccountList},
    {.name = "account archive", .usage = "<name>",
     .description = "Archive an account: it keeps its history, gets no new operations",
     .min_arguments = 1, .max_arguments = 1,
     .options = kNone, .required_options = kNone,
     .handler = commands::AccountArchive},
    {.name = "group add", .usage = "<name> --kind expense|income",
     .description = "Add a group of categories (always at the root, has no operations)",
     .min_arguments = 1, .max_arguments = 1,
     .options = kKind, .required_options = kKind,
     .handler = commands::GroupAdd},
    {.name = "category add", .usage = "<name> [--group NAME] [--kind expense|income]",
     .description = "Add a category, at the root or in a group (--kind: taken from the group)",
     .min_arguments = 1, .max_arguments = 1,
     .options = kCategoryOptions, .required_options = kNone,
     .handler = commands::CategoryAdd},
    {.name = "category list", .usage = "",
     .description = "Show the category tree",
     .min_arguments = 0, .max_arguments = 0,
     .options = kNone, .required_options = kNone,
     .handler = commands::CategoryList},
    {.name = "person add", .usage = "<name>",
     .description = "Add a person you lend to, borrow from or share bills with",
     .min_arguments = 1, .max_arguments = 1,
     .options = kNone, .required_options = kNone,
     .handler = commands::PersonAdd,},
    {.name = "person rename", .usage = "<name> <new name>",
     .description = "Rename a person",
     .min_arguments = 2, .max_arguments = 2,
     .options = kNone, .required_options = kNone,
     .handler = commands::PersonRename,},
    {.name = "person archive", .usage = "<name>",
     .description = "Archive a person whose debts are all settled",
     .min_arguments = 1, .max_arguments = 1,
     .options = kNone, .required_options = kNone,
     .handler = commands::PersonArchive,},
    {.name = "people", .usage = "[--in CODE]",
     .description = "Show who owes you and whom you owe (--in: also the totals converted)",
     .min_arguments = 0, .max_arguments = 0,
     .options = kIn, .required_options = kNone,
     .handler = commands::People,},
    {.name = "label add", .usage = "<name>",
     .description = "Add a label, e.g. \"Vacation 2026.08\", to mark the operations of an occasion",
     .min_arguments = 1, .max_arguments = 1,
     .options = kNone, .required_options = kNone,
     .handler = commands::LabelAdd,},
    {.name = "label rename", .usage = "<name> <new name>",
     .description = "Rename a label",
     .min_arguments = 2, .max_arguments = 2,
     .options = kNone, .required_options = kNone,
     .handler = commands::LabelRename,},
    {.name = "label archive", .usage = "<name>",
     .description = "Archive a label: its operations keep it, new ones cannot get it",
     .min_arguments = 1, .max_arguments = 1,
     .options = kNone, .required_options = kNone,
     .handler = commands::LabelArchive,},
    {.name = "label delete", .usage = "<name>",
     .description = "Delete a label that no operation has",
     .min_arguments = 1, .max_arguments = 1,
     .options = kNone, .required_options = kNone,
     .handler = commands::LabelDelete,},
    {.name = "labels", .usage = "[--all]",
     .description = "List the labels with their number of operations (--all: archived ones too)",
     .min_arguments = 0, .max_arguments = 0,
     .options = kAll, .required_options = kNone,
     .handler = commands::Labels,},
    {.name = "expense",
     .usage = "<account> <category> <amount> [--share NAME=AMOUNT ... | --split NAME,NAME...] "
              "[--date D] [--comment TEXT] [--label NAME ...]",
     .description = "Record money spent (--share, --split: a bill shared with people, "
                    "who then owe you their part; --split divides it equally); the "
                    "account @NAME:CODE: that person paid it for you",
     .min_arguments = 3, .max_arguments = 3,
     .options = kExpenseOptions, .required_options = kNone,
     .handler = commands::Expense,},
    {.name = "income",
     .usage = "<account> <category> <amount> [--date D] [--comment TEXT] [--label NAME ...]",
     .description = "Record money received; the account @NAME:CODE: that person owes "
                    "you it",
     .min_arguments = 3, .max_arguments = 3,
     .options = kOperationOptions, .required_options = kNone,
     .handler = commands::Income},
    {.name = "transfer",
     .usage = "<from> <to> <amount> [--amount-in AMOUNT | --rate X] [--date D] [--comment TEXT] "
              "[--label NAME ...]",
     .description = "Move money between accounts (between currencies: the amount received, "
                    "or the rate X: 1 <from currency> = X <to currency>); @NAME or "
                    "@NAME:CODE is a person: lending, borrowing, paying back",
     .min_arguments = 3, .max_arguments = 3,
     .options = kTransferOptions, .required_options = kNone,
     .handler = commands::Transfer},
    {.name = "refund",
     .usage = "(<account> <category> <amount> | --of ID [<amount>] [--account NAME]) "
              "[--date D] [--comment TEXT] [--label NAME ...]",
     .description = "Record money back for an expense (--of ID: for expense #ID, by default "
                    "to its account, the amount not refunded yet, with its labels)",
     .min_arguments = 0, .max_arguments = 3,
     .options = kRefundOptions, .required_options = kNone,
     .handler = commands::Refund,},
    {.name = "journal",
     .usage = "[--from D] [--to D] [--account NAME|@NAME|@NAME:CODE] [--label NAME]",
     .description = "List operations, oldest first",
     .min_arguments = 0, .max_arguments = 0,
     .options = kJournalOptions, .required_options = kNone,
     .handler = commands::Journal},
    {.name = "report",
     .usage = "[--from D] [--to D] [--account NAME|@NAME|@NAME:CODE] [--category NAME] [--label NAME] [--currency CODE]",
     .description = "Income and expenses by category, per currency (default: this month)",
     .min_arguments = 0, .max_arguments = 0,
     .options = kReportOptions, .required_options = kNone,
     .handler = commands::Report,},
    {.name = "balance", .usage = "[<account>] [--date D] [--in CODE]",
     .description = "Show balances (at the end of day D, default: now; --in: also the total converted)",
     .min_arguments = 0, .max_arguments = 1,
     .options = kBalanceOptions, .required_options = kNone,
     .handler = commands::Balance},
    {.name = "import", .usage = "<backup.xml> [--report FILE] [--replace]",
     .description = "Import the old app's backup (report: <database>.import.txt); asks before replacing data, --replace: without asking",
     .min_arguments = 1, .max_arguments = 1,
     .options = kImportOptions, .required_options = kNone,
     .handler = commands::Import},
}};
// clang-format on

std::string CommandUsage(const CommandSpec& spec) {
  return std::format("Usage: {} {} {}", kProgram, spec.name, spec.usage);
}

RunResult UsageError(std::string_view message, std::string_view hint) {
  return {.exit_code = kExitUsage,
          .output = {},
          .error = std::format("error: {}\n{}\n", message, hint)};
}

std::string GeneralHint() {
  return std::format("Run '{} --help' for the list of commands.", kProgram);
}

bool Contains(std::span<const std::string_view> list, std::string_view value) {
  return std::ranges::find(list, value) != list.end();
}

// The command whose name matches the first one or two positionals.
const CommandSpec* FindCommand(std::span<const std::string_view> words,
                               std::size_t* name_words) {
  for (const std::size_t count : {std::size_t{2}, std::size_t{1}}) {
    if (words.size() < count) {
      continue;
    }
    const std::string name = count == 2 ? std::format("{} {}", words.front(),
                                                      *std::next(words.begin()))
                                        : std::string(words.front());
    // A loop, not std::ranges::find: the iterator of std::array is a pointer in
    // libstdc++ and a class in MSVC, and clang-tidy wants different spellings.
    for (const CommandSpec& command : kCommands) {
      if (command.name == name) {
        *name_words = count;
        return &command;
      }
    }
  }
  return nullptr;
}

}  // namespace

std::optional<std::string_view> CommandCall::Option(
    std::string_view name) const {
  const auto it = options->find(name);
  if (it == options->end()) {
    return std::nullopt;
  }
  return it->second;
}

std::vector<std::string_view> CommandCall::OptionValues(
    std::string_view name) const {
  std::vector<std::string_view> values;
  const auto [first, last] = options->equal_range(name);
  for (auto it = first; it != last; ++it) {
    values.emplace_back(it->second);
  }
  return values;
}

std::span<const CommandSpec> Commands() { return kCommands; }

std::string HelpText() {
  std::string text = std::format(
      "{} - MyMoney on the command line\n\n"
      "Usage: {} [--db FILE] <command> [arguments] [options]\n\n"
      "Commands:\n",
      kProgram, kProgram);
  for (const CommandSpec& spec : kCommands) {
    text += std::format("  {} {}\n      {}\n", spec.name, spec.usage,
                        spec.description);
  }
  text +=
      "\nAccounts, groups and categories are given by name; quote names with "
      "spaces.\n"
      "Amounts: 12.50 or 12,50. Dates: YYYY-MM-DD (default: today).\n"
      "Operations are saved even when an account goes below zero; a warning "
      "line\nnames it, unless the account has --below-zero allowed. So are "
      "refunds that\nadd up to more than their expense.\n"
      "Operations are named by the #id the journal shows.\n"
      "People are written @NAME (in a transfer: a debt in the other account's "
      "currency)\nor @NAME:CODE. A person's balance is what they owe you; "
      "below zero, what you owe.\n"
      "--db FILE: the database to use (default: your user data folder).\n"
      "<command> --help shows the usage of one command.\n";
  return text;
}

std::variant<RunResult, MatchedCommand> Prepare(const ParsedArguments& parsed) {
  const bool help = parsed.options.contains("help");
  if (parsed.positionals.empty()) {
    if (help) {
      return RunResult{.exit_code = kExitOk, .output = HelpText(), .error = {}};
    }
    return UsageError("no command given", GeneralHint());
  }

  std::size_t name_words = 0;
  const CommandSpec* spec = FindCommand(parsed.positionals, &name_words);
  if (spec == nullptr) {
    return UsageError(
        std::format("unknown command '{}'", parsed.positionals.front()),
        GeneralHint());
  }
  if (help) {
    return RunResult{.exit_code = kExitOk,
                     .output = std::format("{}\n{}\n", CommandUsage(*spec),
                                           spec->description),
                     .error = {}};
  }

  std::vector<std::string_view> arguments(
      std::next(parsed.positionals.begin(),
                static_cast<std::ptrdiff_t>(name_words)),
      parsed.positionals.end());
  if (arguments.size() < spec->min_arguments ||
      arguments.size() > spec->max_arguments) {
    return UsageError(
        std::format("wrong number of arguments for '{}'", spec->name),
        CommandUsage(*spec));
  }
  for (const auto& [name, value] : parsed.options) {
    if (!Contains(spec->options, name) && !Contains(kGlobalOptions, name)) {
      return UsageError(
          std::format("'{}' has no option --{}", spec->name, name),
          CommandUsage(*spec));
    }
    if (parsed.options.count(name) > 1 && !Contains(kRepeatableOptions, name)) {
      return UsageError(std::format("option --{} is given twice", name),
                        CommandUsage(*spec));
    }
  }
  for (const std::string_view required : spec->required_options) {
    if (!parsed.options.contains(required)) {
      return UsageError(
          std::format("'{}' needs the option --{}", spec->name, required),
          CommandUsage(*spec));
    }
  }
  return MatchedCommand{
      .spec = spec,
      .call = {.arguments = std::move(arguments), .options = &parsed.options}};
}

RunResult Execute(const MatchedCommand& command, Context& context) {
  core::Result<std::string> output =
      command.spec->handler(context, command.call);
  if (!output) {
    return {.exit_code = kExitError,
            .output = {},
            .error = std::format("error: {}\n", output.error().message)};
  }
  return {.exit_code = kExitOk, .output = std::move(*output), .error = {}};
}

RunResult Run(std::span<const std::string_view> arguments, Context& context) {
  const core::Result<ParsedArguments> parsed = ParseArguments(arguments);
  if (!parsed) {
    return UsageError(parsed.error().message, GeneralHint());
  }
  std::variant<RunResult, MatchedCommand> prepared = Prepare(*parsed);
  if (auto* finished = std::get_if<RunResult>(&prepared)) {
    return std::move(*finished);
  }
  return Execute(std::get<MatchedCommand>(prepared), context);
}

}  // namespace mymoney::cli

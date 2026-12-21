#ifndef MYMONEY_CLI_COMMANDS_COMMAND_HELPERS_H_
#define MYMONEY_CLI_COMMANDS_COMMAND_HELPERS_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cli/command_table.h"
#include "cli/context.h"
#include "core/account.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/repositories/currency_repository.h"
#include "core/strong_id.h"

namespace mymoney::cli::commands {

// Money <-> text for the CLI: "12.50 EUR". Looks up each currency's number of
// decimals once and remembers it (a journal shows many amounts).
class MoneyText {
 public:
  // The repository is not owned and must outlive this object.
  explicit MoneyText(core::CurrencyRepository* currencies);

  [[nodiscard]] core::Result<core::Money> Parse(std::string_view text,
                                                core::CurrencyCode currency);
  [[nodiscard]] core::Result<std::string> Format(const core::Money& money);
  // The currency's number of decimals.
  [[nodiscard]] core::Result<int> Digits(core::CurrencyCode currency);

 private:
  core::CurrencyRepository* currencies_;
  std::map<core::CurrencyCode, int> digits_;
};

// The currency of --in, if given; it must be a known currency.
[[nodiscard]] core::Result<std::optional<core::CurrencyCode>> TargetCurrency(
    const Context& context, const CommandCall& call);

// --- People's accounts (ADR-0023)

// How the CLI names an account: its own name, or "Anna · EUR" for a
// person's debt account.
[[nodiscard]] core::Result<std::string> AccountLabel(
    const Context& context, const core::Account& account);

// The names of all accounts, your own and the people's (archived too).
struct AccountNames {
  std::map<core::AccountId, std::string> labels;   // as AccountLabel()
  std::map<core::AccountId, std::string> persons;  // debt accounts: "Anna"
};
[[nodiscard]] core::Result<AccountNames> LoadAccountNames(
    const Context& context);

// "@Anna" or "@Anna:USD": a person, and maybe the currency of their account.
struct PersonRef {
  std::string_view name;
  std::optional<core::CurrencyCode> currency;
};
// nullopt unless `text` starts with '@'. A ":XYZ" ending is a currency
// only if it is a currency code; otherwise it is part of the name.
[[nodiscard]] std::optional<PersonRef> ParsePersonRef(std::string_view text);

// The note of a joint expense: "your share 30.00 · Anna 30.00, Boris
// 30.00", with the names from `names.persons`; "" for any other operation.
[[nodiscard]] core::Result<std::string> SharesNote(
    const core::OperationDraft& draft, const AccountNames& names,
    MoneyText& money);

// --- Labels (ADR-0024)

// The labels named with --label (repeatable). An unknown name is an error:
// the CLI never creates a label by itself, so a typo cannot slip in.
[[nodiscard]] core::Result<std::vector<core::Label>> LabelOptions(
    const Context& context, const CommandCall& call);

// "[Paris, Rome]", the names sorted, as the journal and the "Added" lines
// show labels; "" for none.
[[nodiscard]] std::string LabelsText(std::vector<std::string> names);

// The date given with --<name>, or `fallback` if the option is missing.
[[nodiscard]] core::Result<std::chrono::year_month_day> DateOption(
    const CommandCall& call, std::string_view name,
    std::chrono::year_month_day fallback);

// The date given with --<name>, or nullopt if the option is missing.
[[nodiscard]] core::Result<std::optional<std::chrono::year_month_day>>
OptionalDateOption(const CommandCall& call, std::string_view name);

// "expense", "income", "transfer", "refund".
[[nodiscard]] std::string_view OperationTypeName(core::OperationType type);

// "auto", "ecb", "cbr", "manual", "off" (ADR-0020).
[[nodiscard]] std::string_view RateSourceText(core::RateSource source);
[[nodiscard]] core::Result<core::RateSource> ParseRateSource(
    std::string_view text);

// How many characters `text` shows on screen: UTF-8 code points, so a
// Cyrillic name counts as many letters as it has, not twice as many bytes.
[[nodiscard]] std::size_t DisplayWidth(std::string_view text);

// The whole file, as bytes; kNotFound if it cannot be read.
[[nodiscard]] core::Result<std::string> ReadFile(std::string_view path);

// A plain text table: columns separated by two spaces, aligned by display
// width, no trailing spaces. A column that is empty in every row is left out.
class TextTable {
 public:
  enum class Align : std::uint8_t { kLeft, kRight };

  explicit TextTable(std::vector<Align> alignment);

  void AddRow(std::vector<std::string> cells);
  [[nodiscard]] std::string Render() const;

 private:
  std::vector<Align> alignment_;
  std::vector<std::vector<std::string>> rows_;
};

}  // namespace mymoney::cli::commands

#endif  // MYMONEY_CLI_COMMANDS_COMMAND_HELPERS_H_

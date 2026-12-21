// End-to-end tests of the CLI (ADR-0014): real commands, real services, a real
// SQLite database - in memory. Commands return text, so the tests compare it.

#include <fstream>
#include <initializer_list>
#include <ios>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

#include "cli/command_table.h"
#include "cli/commands/command_helpers.h"
#include "cli/context.h"
#include "core/rate_feed_samples.h"
#include "core/test_util.h"
#include "storage/app_services.h"
#include "storage/storage.h"

namespace mymoney::cli {
namespace {

class CliTest : public ::testing::Test {
 protected:
  RunResult Run(std::initializer_list<std::string_view> arguments) {
    const std::vector<std::string_view> list(arguments);
    return cli::Run(list, context_);
  }

  // Runs a command that must succeed and returns its output.
  std::string Ok(std::initializer_list<std::string_view> arguments) {
    const RunResult result = Run(arguments);
    EXPECT_EQ(result.exit_code, kExitOk) << result.error;
    return result.output;
  }

  // Runs a command that must fail with exit code 1 and returns its error.
  std::string Error(std::initializer_list<std::string_view> arguments) {
    const RunResult result = Run(arguments);
    EXPECT_EQ(result.exit_code, kExitError) << result.output;
    EXPECT_TRUE(result.output.empty());
    return result.error;
  }

  void AddExampleData() {
    Ok({"currency", "add", "EUR", "--digits", "2"});
    Ok({"currency", "add", "USD", "--digits", "2"});
    Ok({"account", "add", "Card EUR", "--currency", "EUR"});
    Ok({"account", "add", "Cash EUR", "--currency", "EUR"});
    Ok({"account", "add", "Наличные USD", "--currency", "USD"});
    Ok({"group", "add", "Food", "--kind", "expense"});
    Ok({"category", "add", "Groceries", "--group", "Food"});
    Ok({"category", "add", "Restaurants", "--group", "Food"});
    Ok({"category", "add", "Зарплата", "--kind", "income"});
  }

  storage::AppServices services_{storage::OpenStorage(":memory:").value()};
  Context context_ = MakeContext(services_, core::test::Date(2026, 10, 18));
};

TEST_F(CliTest, RecordsAMonthAndShowsJournalAndBalances) {
  AddExampleData();
  EXPECT_EQ(
      Ok({"income", "Card EUR", "Зарплата", "3000", "--date", "2026-10-01"}),
      "Added income #1: 3000.00 EUR to 'Card EUR' (Зарплата) on 2026-10-01.\n");
  EXPECT_EQ(Ok({"transfer", "Card EUR", "Наличные USD", "100", "--amount-in",
                "108.50", "--date", "2026-10-03"}),
            "Added transfer #2: 100.00 EUR from 'Card EUR' to 'Наличные USD' "
            "(108.50 USD) on 2026-10-03.\n");
  // Without --date: the context's "today", 2026-10-18.
  EXPECT_EQ(
      Ok({"expense", "Card EUR", "Restaurants", "12,5", "--comment", "lunch"}),
      "Added expense #3: 12.50 EUR from 'Card EUR' (Restaurants) on "
      "2026-10-18.\n");

  // Columns: #id, date, type, account(s), category, amount (right-aligned),
  // note (refunds), comment; two spaces between columns, widths from the
  // widest cell; a column empty in every row is left out.
  EXPECT_EQ(Ok({"journal"}),
            "#1  2026-10-01  income    Card EUR                 "
            "Зарплата                 "
            "3000.00 EUR\n"
            "#2  2026-10-03  transfer  Card EUR → Наличные USD               "
            "100.00 EUR → 108.50 USD\n"
            "#3  2026-10-18  expense   Card EUR                 "
            "Restaurants               "
            "-12.50 EUR  lunch\n");
  EXPECT_EQ(Ok({"balance"}),
            "Card EUR      2887.50 EUR\n"
            "Cash EUR         0.00 EUR\n"
            "Наличные USD   108.50 USD\n"
            "Total EUR     2887.50 EUR\n"
            "Total USD      108.50 USD\n");
  EXPECT_EQ(Ok({"balance", "Card EUR", "--date", "2026-10-02"}),
            "Card EUR  3000.00 EUR\n");
}

TEST_F(CliTest, JournalFiltersByPeriodAndAccount) {
  AddExampleData();
  Ok({"expense", "Cash EUR", "Groceries", "5", "--date", "2026-09-30"});
  Ok({"expense", "Card EUR", "Groceries", "7", "--date", "2026-10-05"});

  EXPECT_EQ(Ok({"journal", "--from", "2026-10-01"}),
            "#2  2026-10-05  expense  Card EUR  Groceries  -7.00 EUR\n");
  EXPECT_EQ(Ok({"journal", "--account", "Cash EUR"}),
            "#1  2026-09-30  expense  Cash EUR  Groceries  -5.00 EUR\n");
  EXPECT_EQ(Ok({"journal", "--to", "2026-01-01"}), "No operations.\n");
}

// The report (ADR-0025): this month by default; per currency, groups with
// their categories, largest first; transfers do not count.
TEST_F(CliTest, ReportShowsThisMonthByCategory) {
  AddExampleData();
  Ok({"income", "Card EUR", "Зарплата", "3000", "--date", "2026-10-01"});
  Ok({"expense", "Card EUR", "Groceries", "30", "--date", "2026-10-02"});
  Ok({"expense", "Cash EUR", "Groceries", "25", "--date", "2026-10-03"});
  Ok({"expense", "Card EUR", "Restaurants", "40", "--date", "2026-10-04"});
  Ok({"transfer", "Card EUR", "Cash EUR", "100", "--date", "2026-10-05"});
  Ok({"expense", "Card EUR", "Groceries", "20", "--date", "2026-09-30"});

  EXPECT_EQ(Ok({"report"}),
            "2026-10-01 – 2026-10-31\n"
            "\n"
            "EUR\n"
            "Expenses            95.00\n"
            "  Food              95.00\n"
            "    Groceries       55.00\n"
            "    Restaurants     40.00\n"
            "Income            3000.00\n"
            "  Зарплата        3000.00\n"
            "Net              +2905.00\n");
  EXPECT_EQ(Ok({"report", "--from", "2026-09-01", "--to", "2026-09-30"}),
            "2026-09-01 – 2026-09-30\n"
            "\n"
            "EUR\n"
            "Expenses        20.00\n"
            "  Food          20.00\n"
            "    Groceries   20.00\n"
            "Net            -20.00\n");
  EXPECT_EQ(Ok({"report", "--to", "2026-01-01"}),
            "up to 2026-01-01\n"
            "No income or expenses in this period.\n");
}

// The filters pick the operations; --currency shows one currency.
TEST_F(CliTest, ReportFiltersAndPicksACurrency) {
  AddExampleData();
  Ok({"label", "add", "Trip"});
  // Without --date: today, 2026-10-18.
  Ok({"expense", "Card EUR", "Groceries", "30", "--label", "Trip"});
  Ok({"expense", "Cash EUR", "Groceries", "25", "--date", "2026-10-03"});
  Ok({"expense", "Card EUR", "Restaurants", "40", "--date", "2026-10-04"});
  Ok({"expense", "Наличные USD", "Restaurants", "7.25"});

  EXPECT_EQ(Ok({"report", "--currency", "USD"}),
            "2026-10-01 – 2026-10-31\n"
            "\n"
            "USD\n"
            "Expenses          7.25\n"
            "  Food            7.25\n"
            "    Restaurants   7.25\n"
            "Net              -7.25\n");
  EXPECT_EQ(Ok({"report", "--category", "Restaurants"}),
            "2026-10-01 – 2026-10-31\n"
            "\n"
            "EUR\n"
            "Expenses          40.00\n"
            "  Food            40.00\n"
            "    Restaurants   40.00\n"
            "Net              -40.00\n"
            "\n"
            "USD\n"
            "Expenses          7.25\n"
            "  Food            7.25\n"
            "    Restaurants   7.25\n"
            "Net              -7.25\n");
  EXPECT_EQ(Ok({"report", "--account", "Cash EUR"}),
            "2026-10-01 – 2026-10-31\n"
            "\n"
            "EUR\n"
            "Expenses        25.00\n"
            "  Food          25.00\n"
            "    Groceries   25.00\n"
            "Net            -25.00\n");
  EXPECT_EQ(Ok({"report", "--label", "Trip"}),
            "2026-10-01 – 2026-10-31\n"
            "\n"
            "EUR\n"
            "Expenses        30.00\n"
            "  Food          30.00\n"
            "    Groceries   30.00\n"
            "Net            -30.00\n");
  EXPECT_NE(Error({"report", "--category", "Nope"}).find("Nope"),
            std::string::npos);
  EXPECT_FALSE(Error({"report", "--currency", "XYZ"}).empty());
}

TEST_F(CliTest, ListsCatalogData) {
  AddExampleData();
  Ok({"account", "archive", "Cash EUR"});

  EXPECT_EQ(Ok({"currency", "list"}),
            "EUR  2 decimal places  root of all rates\n"
            "USD  2 decimal places  rates: auto\n");
  EXPECT_EQ(Ok({"account", "list"}),
            "Card EUR      EUR\n"
            "Cash EUR      EUR  archived\n"
            "Наличные USD  USD\n");
  // Groups are marked; an empty group is listed too.
  Ok({"group", "add", "Подарки", "--kind", "income"});
  EXPECT_EQ(Ok({"category", "list"}),
            "Food           expense group\n"
            "  Groceries    expense\n"
            "  Restaurants  expense\n"
            "Зарплата       income\n"
            "Подарки        income group\n");
}

TEST_F(CliTest, AddsGroupsAndCategories) {
  Ok({"currency", "add", "EUR", "--digits", "2"});

  EXPECT_EQ(Ok({"group", "add", "Food", "--kind", "expense"}),
            "Added expense group 'Food'.\n");
  // The kind comes from the group; giving the same one again is fine.
  EXPECT_EQ(Ok({"category", "add", "Groceries", "--group", "Food"}),
            "Added expense category 'Groceries' in group 'Food'.\n");
  EXPECT_EQ(
      Ok({"category", "add", "Snacks", "--group", "Food", "--kind", "expense"}),
      "Added expense category 'Snacks' in group 'Food'.\n");
  EXPECT_EQ(Ok({"category", "add", "Transport", "--kind", "expense"}),
            "Added expense category 'Transport'.\n");
}

TEST_F(CliTest, OperationOnAGroupNamesItsCategories) {
  AddExampleData();
  Ok({"group", "add", "Home", "--kind", "expense"});

  RunResult result = Run({"expense", "Card EUR", "Food", "5"});
  EXPECT_EQ(result.exit_code, kExitError);
  EXPECT_EQ(result.error,
            "error: 'Food' is a group; use one of its categories: Groceries, "
            "Restaurants\n");

  result = Run({"expense", "Card EUR", "Home", "5"});
  EXPECT_EQ(result.exit_code, kExitError);
  EXPECT_EQ(result.error,
            "error: 'Home' is a group without categories; add one with "
            "'category add <name> --group \"Home\"'\n");
}

// --rate X: 1 <from currency> = X <to currency> (ADR-0021).
TEST_F(CliTest, TransferBetweenCurrenciesAtARate) {
  AddExampleData();
  Ok({"income", "Card EUR", "Зарплата", "3000", "--date", "2026-10-01"});

  EXPECT_EQ(
      Ok({"transfer", "Card EUR", "Наличные USD", "100", "--rate", "1,0842"}),
      "Added transfer #2: 100.00 EUR from 'Card EUR' to 'Наличные USD' "
      "(108.42 USD) on 2026-10-18.\n");
  // 10.05 * 1.5 = 15.075: rounded half away from zero.
  EXPECT_EQ(
      Ok({"transfer", "Card EUR", "Наличные USD", "10.05", "--rate", "1.5"}),
      "Added transfer #3: 10.05 EUR from 'Card EUR' to 'Наличные USD' "
      "(15.08 USD) on 2026-10-18.\n");
  EXPECT_EQ(Ok({"balance", "Наличные USD"}), "Наличные USD  123.50 USD\n");
}

TEST_F(CliTest, TransferRateErrors) {
  AddExampleData();

  EXPECT_EQ(Error({"transfer", "Card EUR", "Наличные USD", "100"}),
            "error: 'Card EUR' is in EUR and 'Наличные USD' in USD: give the "
            "received amount with --amount-in or the rate with --rate\n");
  EXPECT_EQ(Error({"transfer", "Card EUR", "Наличные USD", "100", "--rate",
                   "1.1", "--amount-in", "110"}),
            "error: give either --amount-in or --rate, not both\n");
  EXPECT_EQ(Error({"transfer", "Card EUR", "Cash EUR", "100", "--rate", "1"}),
            "error: 'Card EUR' and 'Cash EUR' are both in EUR: --rate is only "
            "for transfers between currencies\n");
  EXPECT_EQ(
      Error({"transfer", "Card EUR", "Наличные USD", "100", "--rate", "0"}),
      "error: '0' is not a rate: give a number above zero with at most 8 "
      "decimals, e.g. 1.0842\n");
  EXPECT_EQ(Ok({"journal"}), "No operations.\n");
}

// A balance below zero is a warning, not an error (ADR-0021): the operation
// is saved and the command exits with 0.
TEST_F(CliTest, WarnsWhenAnAccountGoesBelowZero) {
  AddExampleData();
  Ok({"income", "Card EUR", "Зарплата", "100", "--date", "2026-10-01"});

  EXPECT_EQ(
      Ok({"expense", "Card EUR", "Groceries", "120", "--date", "2026-10-05"}),
      "Added expense #2: 120.00 EUR from 'Card EUR' (Groceries) on "
      "2026-10-05.\n"
      "Warning: 'Card EUR' goes below zero: -20.00 EUR on 2026-10-05.\n");
  // A transfer warns about its source only; the lowest balance counts.
  EXPECT_EQ(Ok({"transfer", "Card EUR", "Наличные USD", "5", "--rate", "1.1",
                "--date", "2026-10-03"}),
            "Added transfer #3: 5.00 EUR from 'Card EUR' to 'Наличные USD' "
            "(5.50 USD) on 2026-10-03.\n"
            "Warning: 'Card EUR' goes below zero: -25.00 EUR on 2026-10-05.\n");
  // An income does not lower a balance, so it never warns.
  EXPECT_EQ(Ok({"income", "Card EUR", "Зарплата", "10"}),
            "Added income #4: 10.00 EUR to 'Card EUR' (Зарплата) on "
            "2026-10-18.\n");
  EXPECT_EQ(Ok({"balance", "Card EUR"}), "Card EUR  -15.00 EUR\n");

  EXPECT_EQ(Ok({"account", "set", "Card EUR", "--below-zero", "allowed"}),
            "Account 'Card EUR' may go below zero now.\n");
  EXPECT_EQ(Ok({"expense", "Card EUR", "Groceries", "1"}),
            "Added expense #5: 1.00 EUR from 'Card EUR' (Groceries) on "
            "2026-10-18.\n");
  EXPECT_EQ(Ok({"account", "set", "Card EUR", "--below-zero", "warn"}),
            "Account 'Card EUR' warns when it goes below zero now.\n");
  // Only the days from the operation's date on count: not -25.00 on 10-05.
  EXPECT_EQ(Ok({"expense", "Card EUR", "Groceries", "1"}),
            "Added expense #6: 1.00 EUR from 'Card EUR' (Groceries) on "
            "2026-10-18.\n"
            "Warning: 'Card EUR' goes below zero: -17.00 EUR on 2026-10-18.\n");
}

// ADR-0022: a refund of an expense (--of) or without a link.
TEST_F(CliTest, RecordsRefundsAndShowsThemInTheJournal) {
  AddExampleData();
  Ok({"income", "Card EUR", "Зарплата", "300", "--date", "2026-10-01"});
  EXPECT_EQ(Ok({"expense", "Card EUR", "Restaurants", "100", "--date",
                "2026-10-05", "--comment", "Train ticket"}),
            "Added expense #2: 100.00 EUR from 'Card EUR' (Restaurants) on "
            "2026-10-05.\n");

  // A partial refund, to another account in the expense's currency.
  EXPECT_EQ(Ok({"refund", "--of", "2", "40", "--account", "Cash EUR", "--date",
                "2026-10-10"}),
            "Added refund #3 of expense #2: 40.00 EUR to 'Cash EUR' "
            "(Restaurants) on 2026-10-10.\n");
  // Without an amount: the rest, to the expense's account. "#2" works too.
  EXPECT_EQ(Ok({"refund", "--of", "#2"}),
            "Added refund #4 of expense #2: 60.00 EUR to 'Card EUR' "
            "(Restaurants) on 2026-10-18.\n");
  // Without a link: cashback.
  EXPECT_EQ(
      Ok({"refund", "Card EUR", "Groceries", "1,5", "--comment", "cashback"}),
      "Added refund #5: 1.50 EUR to 'Card EUR' (Groceries) on "
      "2026-10-18.\n");

  EXPECT_EQ(Ok({"journal"}),
            "#1  2026-10-01  income   Card EUR  Зарплата      300.00 EUR\n"
            "#2  2026-10-05  expense  Card EUR  Restaurants  -100.00 EUR  "
            "refunded 100.00 of 100.00  Train ticket\n"
            "#3  2026-10-10  refund   Cash EUR  Restaurants   +40.00 EUR  "
            "refund of #2\n"
            "#4  2026-10-18  refund   Card EUR  Restaurants   +60.00 EUR  "
            "refund of #2\n"
            "#5  2026-10-18  refund   Card EUR  Groceries      +1.50 EUR" +
                std::string(29, ' ') + "cashback\n");
  EXPECT_EQ(Ok({"balance"}),
            "Card EUR      261.50 EUR\n"
            "Cash EUR       40.00 EUR\n"
            "Наличные USD    0.00 USD\n"
            "Total EUR     301.50 EUR\n"
            "Total USD       0.00 USD\n");
}

// More refunds than the expense is a warning, not an error (ADR-0022).
TEST_F(CliTest, WarnsWhenRefundsAddUpToMoreThanTheExpense) {
  AddExampleData();
  Ok({"expense", "Card EUR", "Restaurants", "100", "--date", "2026-10-05"});
  Ok({"refund", "--of", "1", "80"});

  EXPECT_EQ(Ok({"refund", "--of", "1", "30"}),
            "Added refund #3 of expense #1: 30.00 EUR to 'Card EUR' "
            "(Restaurants) on 2026-10-18.\n"
            "Warning: the refunds of expense #1 add up to 110.00 EUR, more "
            "than the expense (100.00 EUR).\n");
  EXPECT_EQ(Ok({"journal", "--to", "2026-10-05"}),
            "#1  2026-10-05  expense  Card EUR  Restaurants  -100.00 EUR  "
            "refunded 110.00 of 100.00, more than spent\n");
  // Nothing is left to refund, so the amount must be given.
  EXPECT_EQ(Error({"refund", "--of", "1"}),
            "error: expense #1 is refunded in full already; give the amount "
            "to refund more\n");
}

// Income #1 and expense #2 (100.00 EUR on 2026-10-05) to refund.
class CliRefundErrorTest : public CliTest {
 protected:
  void SetUp() override {
    AddExampleData();
    Ok({"income", "Card EUR", "Зарплата", "300", "--date", "2026-10-01"});
    Ok({"expense", "Card EUR", "Restaurants", "100", "--date", "2026-10-05"});
  }
};

TEST_F(CliRefundErrorTest, LinkErrorsSayWhy) {
  EXPECT_EQ(Error({"refund", "--of", "1"}),
            "error: operation #1 is not an expense; only expenses can be "
            "refunded\n");
  EXPECT_EQ(Error({"refund", "--of", "x1"}),
            "error: 'x1' is not an operation id: give the number the journal "
            "shows, e.g. 12 or #12\n");
  EXPECT_EQ(Error({"refund", "--of", "2", "10", "--account", "Наличные USD"}),
            "error: the expense is in EUR: its refund goes to an account in "
            "EUR too\n");
  EXPECT_EQ(Error({"refund", "--of", "2", "--date", "2026-10-04"}),
            "error: a refund cannot be dated before its expense "
            "(2026-10-05)\n");
}

TEST_F(CliRefundErrorTest, ArgumentErrorsSayWhy) {
  EXPECT_EQ(Error({"refund", "--of", "2", "10", "20"}),
            "error: 'refund --of' takes one argument at most: the amount; the "
            "category is the expense's, the account goes with --account\n");
  EXPECT_EQ(Error({"refund", "Card EUR", "Groceries"}),
            "error: 'refund' needs <account> <category> <amount>, or --of "
            "<id> for a refund of an expense\n");
  EXPECT_EQ(
      Error({"refund", "Card EUR", "Groceries", "5", "--account", "Cash EUR"}),
      "error: --account is for 'refund --of'; without --of, the account "
      "is the first argument\n");
}

TEST_F(CliRefundErrorTest, OtherErrorsExitWithOneAndSaveNothing) {
  for (const std::initializer_list<std::string_view> arguments : {
           std::initializer_list<std::string_view>{"refund", "--of", "99"},
           {"refund", "--of", "0"},
           {"refund", "--of", "2", "-5"},
           {"refund", "Card EUR", "Зарплата", "5"},  // an income category
           {"refund", "Card EUR", "Food", "5"},      // a group
       }) {
    const RunResult result = Run(arguments);
    EXPECT_EQ(result.exit_code, kExitError) << result.error;
    EXPECT_TRUE(result.error.starts_with("error: ")) << result.error;
  }
  EXPECT_EQ(Ok({"journal", "--from", "2026-10-06"}), "No operations.\n");
}

TEST_F(CliTest, AccountsThatMayGoBelowZero) {
  AddExampleData();

  EXPECT_EQ(Ok({"account", "add", "Credit card", "--currency", "EUR",
                "--below-zero", "allowed"}),
            "Added account 'Credit card' (EUR), may go below zero.\n");
  EXPECT_EQ(Ok({"account", "add", "Savings", "--currency", "EUR",
                "--below-zero", "warn"}),
            "Added account 'Savings' (EUR).\n");
  Ok({"account", "set", "Cash EUR", "--below-zero", "allowed"});
  Ok({"account", "archive", "Cash EUR"});
  EXPECT_EQ(Ok({"expense", "Credit card", "Groceries", "50"}),
            "Added expense #1: 50.00 EUR from 'Credit card' (Groceries) on "
            "2026-10-18.\n");

  EXPECT_EQ(Ok({"account", "list"}),
            "Card EUR      EUR\n"
            "Cash EUR      EUR  archived, may go below zero\n"
            "Наличные USD  USD\n"
            "Credit card   EUR  may go below zero\n"
            "Savings       EUR\n");
  EXPECT_EQ(Error({"account", "add", "Loan", "--currency", "EUR",
                   "--below-zero", "never"}),
            "error: unknown --below-zero 'never': use allowed or warn\n");
}

TEST_F(CliTest, DomainErrorsExitWithOne) {
  AddExampleData();
  Ok({"account", "archive", "Cash EUR"});
  Ok({"category", "add", "Transport", "--kind", "expense"});

  for (const std::initializer_list<std::string_view> arguments : {
           std::initializer_list<std::string_view>{"account", "add", "Card EUR",
                                                   "--currency", "EUR"},
           {"category", "add", "Food", "--kind", "income"},
           {"group", "add", "Groceries", "--kind", "expense"},
           {"group", "add", "Bills", "--kind", "spending"},
           {"category", "add", "Taxi"},  // no --kind and no --group
           {"category", "add", "Taxi", "--group", "Transport"},  // a category
           {"category", "add", "Taxi", "--group", "Nowhere"},
           {"category", "add", "Bonus", "--group", "Food", "--kind", "income"},
           {"expense", "Card EUR", "Groceries", "12.505"},
           {"expense", "Card EUR", "Зарплата", "5"},
           {"expense", "Card EUR", "Food", "5"},  // a group
           {"expense", "Nowhere", "Groceries", "5"},
           {"expense", "Cash EUR", "Groceries", "5"},  // archived
           {"transfer", "Card EUR", "Наличные USD", "5"},
           {"transfer", "Card EUR", "Наличные USD", "5", "--rate", "-1"},
           {"transfer", "Card EUR", "Наличные USD", "5", "--rate", "abc"},
           {"expense", "Card EUR", "Groceries", "5", "--date", "2026-02-30"},
           {"account", "set", "Card EUR", "--below-zero", "yes"},
           {"account", "set", "Nowhere", "--below-zero", "allowed"},
       }) {
    const RunResult result = Run(arguments);
    EXPECT_EQ(result.exit_code, kExitError) << *arguments.begin();
    EXPECT_TRUE(result.error.starts_with("error: ")) << result.error;
    EXPECT_TRUE(result.output.empty());
  }
}

TEST_F(CliTest, UsageErrorsExitWithTwo) {
  for (const std::initializer_list<std::string_view> arguments : {
           std::initializer_list<std::string_view>{},
           {"frobnicate"},
           {"journal", "--color", "red"},
           {"account", "add", "Cash"},  // --currency is required
           {"account", "set", "Cash"},  // --below-zero is required
           {"group", "add", "Bills"},   // --kind is required
           {"category", "add", "Taxi", "--parent", "Food"},  // was M3 syntax
           {"expense", "Cash", "Food"},
           {"journal", "--from"},
           {"currency", "set", "USD"},   // --rates is required
           {"rate", "set", "USD", "1"},  // --quote is required
           {"rate", "list", "USD", "EUR"},
           {"rate", "import"},
           {"refund", "Card", "Food", "5", "extra"},
           {"journal", "--from", "2026-01-01", "--from", "2026-02-01"},
           {"people", "Anna"},
           {"person", "rename", "Anna"},
       }) {
    const RunResult result = Run(arguments);
    EXPECT_EQ(result.exit_code, kExitUsage) << result.error;
    EXPECT_TRUE(result.error.starts_with("error: ")) << result.error;
  }
}

TEST_F(CliTest, HelpListsEveryCommand) {
  const std::string help = Ok({"--help"});

  for (const CommandSpec& command : Commands()) {
    EXPECT_NE(help.find(command.name), std::string::npos) << command.name;
  }
  EXPECT_EQ(Ok({"transfer", "--help"}).find("Usage: mymoney-cli transfer"), 0U);
}

// Exchange rates (ADR-0020). The feed samples are dated 2026-12-04 (ECB) and
// 2026-12-05 (CBR); "today" is the Monday after.
class CliRatesTest : public CliTest {
 protected:
  CliRatesTest() { context_.today = core::test::Date(2026, 12, 7); }

  void AddCurrencies() {
    for (const std::string_view code : {"EUR", "USD", "KZT", "USDT"}) {
      Ok({"currency", "add", code, "--digits", "2"});
    }
  }

  // Writes a file to the test's temporary folder and returns its path.
  static std::string WriteFile(std::string_view name, std::string_view text) {
    std::string path = ::testing::TempDir() + std::string(name);
    std::ofstream(path, std::ios::binary) << text;
    return path;
  }

  void ImportBothFeeds() {
    Ok({"rate", "import", WriteFile("ecb.xml", core::test::kEcbFeed)});
    Ok({"rate", "import", WriteFile("cbr.xml", core::test::kCbrFeed)});
  }
};

TEST_F(CliRatesTest, ImportsTheFeedsOfTheCentralBanks) {
  AddCurrencies();
  const std::string ecb = WriteFile("ecb.xml", core::test::kEcbFeed);
  const std::string cbr = WriteFile("cbr.xml", core::test::kCbrFeed);

  // Only the user's currencies are stored.
  EXPECT_EQ(Ok({"rate", "import", ecb}),
            "Read the ECB feed of 2026-12-04 (5 rates).\n"
            "Stored 1 rate:\n"
            "  USD  1 EUR = 1.0801 USD  2026-12-04\n");
  // KZT is quoted in RUB, so RUB is added with its rate in EUR; USD keeps
  // its ECB rate.
  EXPECT_EQ(Ok({"rate", "import", cbr}),
            "Read the CBR feed of 2026-12-05 (5 rates).\n"
            "Stored 2 rates:\n"
            "  KZT  100 KZT = 18.2363 RUB  2026-12-05\n"
            "  RUB  1 EUR = 90.2736 RUB    2026-12-05\n"
            "Added currencies the rates are quoted in: RUB.\n");
  EXPECT_EQ(Ok({"rate", "import", ecb}),
            "Read the ECB feed of 2026-12-04 (5 rates).\n"
            "No new rates stored.\n");

  EXPECT_EQ(Ok({"rate", "list"}),
            "EUR         root of all rates\n"
            "KZT   auto  100 KZT = 18.2363 RUB  2026-12-05  cbr\n"
            "RUB   auto  1 EUR = 90.2736 RUB    2026-12-05  cbr\n"
            "USD   auto  1 EUR = 1.0801 USD     2026-12-04  ecb\n"
            "USDT  auto  no rate\n");
  EXPECT_EQ(Ok({"rate", "list", "KZT"}),
            "2026-12-05  100 KZT = 18.2363 RUB  cbr\n");
  EXPECT_EQ(Ok({"rate", "list", "USDT"}), "No rates of USDT yet.\n");
}

TEST_F(CliRatesTest, SetsManualRatesAndRateSources) {
  AddCurrencies();
  ImportBothFeeds();

  EXPECT_EQ(Ok({"rate", "set", "USDT", "0,9995", "--quote", "USD"}),
            "Set a manual rate of USDT on 2026-12-07: 1 USDT = 0.9995 USD.\n");
  EXPECT_EQ(Ok({"rate", "set", "KZT", "0.19", "--quote", "RUB", "--units",
                "100", "--date", "2026-12-01"}),
            "Set a manual rate of KZT on 2026-12-01: 100 KZT = 0.19 RUB.\n");
  EXPECT_EQ(Ok({"currency", "set", "USDT", "--rates", "manual"}),
            "Currency USDT now takes its rates from: manual.\n");
  EXPECT_EQ(Ok({"rate", "list", "KZT"}),
            "2026-12-05  100 KZT = 18.2363 RUB  cbr\n"
            "2026-12-01  100 KZT = 0.19 RUB     manual\n");

  // A rate more than a week old is marked: USD's is 8 days old, KZT's 7.
  context_.today = core::test::Date(2026, 12, 12);
  EXPECT_EQ(Ok({"rate", "list"}),
            "EUR           root of all rates\n"
            "KZT   auto    100 KZT = 18.2363 RUB  2026-12-05  cbr\n"
            "RUB   auto    1 EUR = 90.2736 RUB    2026-12-05  cbr\n"
            "USD   auto    1 EUR = 1.0801 USD     2026-12-04  ecb     old\n"
            "USDT  manual  1 USDT = 0.9995 USD    2026-12-07  manual\n");
}

TEST_F(CliRatesTest, BalanceConvertsTheTotals) {
  AddCurrencies();
  ImportBothFeeds();
  Ok({"category", "add", "Gift", "--kind", "income"});
  for (const auto& [account, currency, amount] : {
           std::tuple<std::string_view, std::string_view, std::string_view>{
               "Card", "EUR", "1000"},
           {"Cash", "USD", "108.01"},
           {"Kaspi", "KZT", "100000"},
           {"Wallet", "USDT", "50"},
       }) {
    Ok({"account", "add", account, "--currency", currency});
    Ok({"income", account, "Gift", amount});
  }
  const std::string balances =
      "Card              1000.00 EUR\n"
      "Cash               108.01 USD\n"
      "Kaspi           100000.00 KZT\n"
      "Wallet             50.00 USDT\n"
      "Total EUR         1000.00 EUR\n"
      "Total KZT       100000.00 KZT\n"
      "Total USD          108.01 USD\n"
      "Total USDT         50.00 USDT\n";

  // 108.01 USD = 100.00 EUR; 100000 KZT = 18236.30 RUB = 202.01 EUR. USDT has
  // no rate: it is named, never counted as 0.
  EXPECT_EQ(Ok({"balance", "--in", "EUR"}),
            balances +
                "≈ Total in EUR    1302.01 EUR\n"
                "Not in the total (no exchange rate to EUR): 50.00 USDT\n");
  // 50 USDT = 49.975 USD = 46.27 EUR.
  Ok({"rate", "set", "USDT", "0.9995", "--quote", "USD"});
  EXPECT_EQ(Ok({"balance", "--in", "EUR"}),
            balances + "≈ Total in EUR    1348.28 EUR\n");
}

TEST_F(CliRatesTest, RateErrorsExitWithOne) {
  using Arguments = std::initializer_list<std::string_view>;
  AddCurrencies();
  ImportBothFeeds();
  const std::string not_a_feed = WriteFile("notes.xml", "<notes/>");
  const std::string missing = ::testing::TempDir() + "missing.xml";

  for (const Arguments arguments : {
           Arguments{"currency", "set", "XYZ", "--rates", "ecb"},
           {"currency", "set", "USD", "--rates", "weekly"},
           {"rate", "set", "USDT", "0", "--quote", "USD"},
           {"rate", "set", "USDT", "1.123456789", "--quote", "USD"},
           {"rate", "set", "USDT", "1", "--quote", "XYZ"},
           {"rate", "set", "USDT", "1", "--quote", "USDT"},
           {"rate", "set", "USDT", "1", "--quote", "USD", "--units", "0"},
           {"rate", "set", "USDT", "1", "--quote", "USD", "--units", "1.5"},
           {"rate", "list", "XYZ"},
           {"rate", "import", not_a_feed},
           {"rate", "import", missing},
           {"balance", "--in", "XYZ"},
       }) {
    const RunResult result = Run(arguments);
    EXPECT_EQ(result.exit_code, kExitError) << result.error;
    EXPECT_TRUE(result.error.starts_with("error: ")) << result.error;
    EXPECT_TRUE(result.output.empty());
  }
}

TEST_F(CliRatesTest, RateRuleViolationsSayWhy) {
  AddCurrencies();
  ImportBothFeeds();
  Ok({"rate", "set", "USDT", "0.9995", "--quote", "USD"});
  // RUB in USDT is allowed; it makes the CBR (RUB) a cycle for USDT below.
  Ok({"rate", "set", "RUB", "0.0111", "--quote", "USDT"});

  EXPECT_EQ(Run({"rate", "set", "EUR", "1", "--quote", "USD"}).error,
            "error: EUR is the root of all exchange rates and has no rate "
            "itself\n");
  EXPECT_EQ(Run({"currency", "set", "EUR", "--rates", "ecb"}).error,
            "error: EUR is the root of all exchange rates and has no rate "
            "itself\n");
  EXPECT_EQ(Run({"rate", "set", "RUB", "0.005", "--quote", "KZT"}).error,
            "error: the rates of KZT lead back to RUB: a rate of RUB in KZT "
            "would form a cycle\n");
  EXPECT_EQ(Run({"currency", "set", "USDT", "--rates", "cbr"}).error,
            "error: the rates of RUB lead back to USDT: a rate of USDT in RUB "
            "would form a cycle\n");
}

// --- People and debts (ADR-0023)

class CliPeopleTest : public CliTest {
 protected:
  CliPeopleTest() {
    AddExampleData();
    // No below-zero warnings: the accounts start empty.
    Ok({"account", "set", "Card EUR", "--below-zero", "allowed"});
    Ok({"account", "set", "Cash EUR", "--below-zero", "allowed"});
    Ok({"person", "add", "Anna"});
    Ok({"person", "add", "Boris"});
  }
};

TEST_F(CliPeopleTest, LendingAndBorrowingAreTransfers) {
  EXPECT_EQ(Ok({"people"}),
            "Anna   no debts\n"
            "Boris  no debts\n"
            "No debts.\n");
  // @Anna is a debt in the other account's currency.
  EXPECT_EQ(Ok({"transfer", "Card EUR", "@Anna", "100"}),
            "Added transfer #1: 100.00 EUR from 'Card EUR' to 'Anna · EUR' on "
            "2026-10-18.\n");
  EXPECT_EQ(Ok({"transfer", "@Anna", "Cash EUR", "40"}),
            "Added transfer #2: 40.00 EUR from 'Anna · EUR' to 'Cash EUR' on "
            "2026-10-18.\n");
  // Boris lends you dollars: you owe him.
  EXPECT_EQ(Ok({"transfer", "@Boris:USD", "Наличные USD", "20"}),
            "Added transfer #3: 20.00 USD from 'Boris · USD' to 'Наличные USD' "
            "on 2026-10-18.\n");

  EXPECT_EQ(Ok({"people"}),
            "Anna   owes you  60.00 EUR\n"
            "Boris  you owe   20.00 USD\n"
            "Owed to you: 60.00 EUR\n"
            "You owe: 20.00 USD\n");
  // Own accounts and their totals stay as they were.
  EXPECT_EQ(Ok({"balance"}),
            "Card EUR      -100.00 EUR\n"
            "Cash EUR        40.00 EUR\n"
            "Наличные USD    20.00 USD\n"
            "Total EUR      -60.00 EUR\n"
            "Total USD       20.00 USD\n");
}

TEST_F(CliPeopleTest, SharedBillsAreJointExpenses) {
  EXPECT_EQ(Ok({"expense", "Card EUR", "Restaurants", "100", "--split",
                "Anna, Boris", "--comment", "dinner"}),
            "Added expense #1: 100.00 EUR from 'Card EUR' (Restaurants) on "
            "2026-10-18; your share 33.34 · Anna 33.33, Boris 33.33.\n");
  EXPECT_EQ(Ok({"expense", "Cash EUR", "Groceries", "50", "--share", "Boris=20",
                "--share", "@Anna=10,5"}),
            "Added expense #2: 50.00 EUR from 'Cash EUR' (Groceries) on "
            "2026-10-18; your share 19.50 · Boris 20.00, Anna 10.50.\n");
  Ok({"transfer", "@Anna", "Card EUR", "43.83", "--date", "2026-10-20"});

  EXPECT_EQ(Ok({"journal"}),
            "#1  2026-10-18  expense   Card EUR               Restaurants  "
            "-100.00 EUR  your share 33.34 · Anna 33.33, Boris 33.33  dinner\n"
            "#2  2026-10-18  expense   Cash EUR               Groceries     "
            "-50.00 EUR  your share 19.50 · Boris 20.00, Anna 10.50\n"
            "#3  2026-10-20  transfer  Anna · EUR → Card EUR                 "
            "43.83 EUR\n");
  EXPECT_EQ(Ok({"journal", "--account", "@Boris"}).substr(0, 8), "#1  2026");
  EXPECT_EQ(Ok({"people"}),
            "Anna   no debts\n"
            "Boris  owes you  53.33 EUR\n"
            "Owed to you: 53.33 EUR\n");
}

// ADR-0023 amendment (2026-12-21): a person's account pays an expense for
// you, or gets an income.
TEST_F(CliPeopleTest, APersonCanPayForYou) {
  EXPECT_EQ(Ok({"expense", "@Anna:EUR", "Restaurants", "30"}),
            "Added expense #1: 30.00 EUR from 'Anna · EUR' (Restaurants) on "
            "2026-10-18.\n");
  EXPECT_EQ(Ok({"income", "@Boris:USD", "Зарплата", "50"}),
            "Added income #2: 50.00 USD to 'Boris · USD' (Зарплата) on "
            "2026-10-18.\n");

  EXPECT_EQ(Ok({"people"}),
            "Anna   you owe   30.00 EUR\n"
            "Boris  owes you  50.00 USD\n"
            "Owed to you: 50.00 USD\n"
            "You owe: 30.00 EUR\n");
  EXPECT_EQ(
      Error({"expense", "@Anna:EUR", "Restaurants", "30", "--split", "Boris"}),
      "error: a joint expense is paid from one of your own accounts, "
      "not from Anna's account in EUR\n");
  EXPECT_EQ(Error({"refund", "@Anna:EUR", "Restaurants", "5"}),
            "error: a refund goes to one of your own accounts, not to Anna's "
            "account in EUR\n");
  EXPECT_EQ(Error({"income", "@Anna", "Зарплата", "10"}),
            "error: give the currency of the debt: @Anna:CODE\n");
}

TEST_F(CliPeopleTest, JournalFiltersByPerson) {
  Ok({"transfer", "Card EUR", "@Anna", "10"});
  Ok({"transfer", "Наличные USD", "@Anna", "5"});
  Ok({"transfer", "Card EUR", "@Boris", "7"});

  const auto ids = [&](std::string_view account) {
    const std::string journal = Ok({"journal", "--account", account});
    std::string result;
    for (const auto line : std::views::split(journal, '\n')) {
      if (!line.empty()) {
        result += std::string_view(line.begin(), line.end()).substr(0, 2);
      }
    }
    return result;
  };
  EXPECT_EQ(ids("@Anna"), "#1#2");
  EXPECT_EQ(ids("@Anna:USD"), "#2");
  EXPECT_EQ(ids("Card EUR"), "#1#3");
}

TEST_F(CliPeopleTest, RenamesAndArchivesPeople) {
  Ok({"person", "add", "Clara"});
  EXPECT_EQ(Ok({"person", "rename", "Clara", "Klara"}),
            "Renamed person 'Clara' to 'Klara'.\n");
  EXPECT_EQ(Ok({"person", "archive", "Klara"}), "Archived person 'Klara'.\n");
  Ok({"transfer", "Card EUR", "@Anna", "10"});

  EXPECT_EQ(Error({"person", "archive", "Anna"}),
            "error: 'Anna' still has a debt in EUR; settle it before "
            "archiving\n");
  EXPECT_EQ(Error({"transfer", "Card EUR", "@Klara", "10"}),
            "error: 'Klara' is archived\n");
  EXPECT_EQ(Ok({"people"}),
            "Anna   owes you  10.00 EUR\n"
            "Boris  no debts\n"
            "Owed to you: 10.00 EUR\n");
}

TEST_F(CliPeopleTest, PeopleErrorsSayWhy) {
  Ok({"expense", "Card EUR", "Restaurants", "90", "--split", "Anna"});

  EXPECT_EQ(Error({"transfer", "@Anna", "@Boris", "10"}),
            "error: give the currency of the debt: @Boris:CODE\n");
  EXPECT_EQ(
      Error({"expense", "Card EUR", "Restaurants", "90", "--share", "Anna"}),
      "error: --share 'Anna' needs NAME=AMOUNT, e.g. --share Anna=30\n");
  EXPECT_EQ(Error({"expense", "Card EUR", "Restaurants", "90", "--share",
                   "Anna=10", "--split", "Boris"}),
            "error: give either --share or --split, not both\n");
  EXPECT_EQ(Error({"expense", "Card EUR", "Restaurants", "90", "--share",
                   "Anna=50", "--share", "Boris=41"}),
            "error: the shares add up to 9100 minor units, more than the "
            "expense (9000)\n");
  EXPECT_EQ(Error({"refund", "--of", "1"}),
            "error: a joint expense cannot be refunded with a link yet; "
            "refund your share without a link and settle the debts with "
            "transfers\n");
  EXPECT_EQ(Error({"person", "add", "Anna"}).substr(0, 7), "error: ");
  // Nothing but the first expense was saved.
  EXPECT_EQ(Ok({"journal"}).find("#2"), std::string::npos);
}

TEST_F(CliRatesTest, PeopleConvertsTheTotals) {
  AddCurrencies();
  ImportBothFeeds();
  Ok({"account", "add", "Card", "--currency", "EUR"});
  Ok({"account", "add", "Wallet", "--currency", "USDT"});
  Ok({"person", "add", "Anna"});
  Ok({"transfer", "Card", "@Anna", "100"});
  Ok({"transfer", "Card", "@Anna:USD", "100", "--amount-in", "108.01"});
  Ok({"transfer", "@Anna:USDT", "Wallet", "5"});

  EXPECT_EQ(Ok({"people", "--in", "EUR"}),
            "Anna  owes you  100.00 EUR\n"
            "      owes you  108.01 USD\n"
            "      you owe    5.00 USDT\n"
            "Owed to you: 100.00 EUR, 108.01 USD (≈ 200.00 EUR)\n"
            "You owe: 5.00 USDT\n"
            "Not in the ≈ totals (no exchange rate to EUR): 5.00 USDT\n");
}

TEST(TextTableTest, AlignsByDisplayWidthNotBytes) {
  commands::TextTable table(
      {commands::TextTable::Align::kLeft, commands::TextTable::Align::kRight});
  table.AddRow({"Ab", "1.00"});
  table.AddRow({"Ящик", "10.00"});  // 4 letters, 8 bytes

  EXPECT_EQ(table.Render(), "Ab     1.00\nЯщик  10.00\n");
  EXPECT_EQ(commands::DisplayWidth("Ящик"), 4U);
}

TEST(TextTableTest, LeavesOutColumnsThatAreEmptyInEveryRow) {
  using Align = commands::TextTable::Align;
  commands::TextTable table({Align::kLeft, Align::kLeft, Align::kLeft});
  table.AddRow({"a", "", "x"});
  table.AddRow({"bb", "", ""});

  EXPECT_EQ(table.Render(), "a   x\nbb\n");
}

// --- Labels (ADR-0024)

class CliLabelsTest : public CliTest {
 protected:
  CliLabelsTest() {
    AddExampleData();
    // No below-zero warnings: the accounts start empty.
    Ok({"account", "set", "Card EUR", "--below-zero", "allowed"});
    Ok({"account", "set", "Cash EUR", "--below-zero", "allowed"});
  }
};

TEST_F(CliLabelsTest, ManagesTheLabelCatalogue) {
  EXPECT_EQ(Ok({"labels"}), "No labels yet. Add one with 'label add'.\n");
  EXPECT_EQ(Ok({"label", "add", " Rome 2027 "}), "Added label 'Rome 2027'.\n");
  EXPECT_EQ(Ok({"label", "add", "Trip"}), "Added label 'Trip'.\n");
  EXPECT_EQ(Ok({"label", "rename", "Rome 2027", "Roma"}),
            "Renamed label 'Rome 2027' to 'Roma'.\n");
  Ok({"expense", "Card EUR", "Restaurants", "10", "--label", "Roma"});

  EXPECT_EQ(Ok({"labels"}),
            "Roma  1  operation\n"
            "Trip  0  operations\n");
  EXPECT_EQ(Ok({"label", "archive", "Trip"}),
            "Archived label 'Trip': its operations keep it, new ones cannot "
            "get it.\n");
  EXPECT_EQ(Ok({"labels"}), "Roma  1  operation\n");
  EXPECT_EQ(Ok({"labels", "--all"}),
            "Roma  1  operation\n"
            "Trip  0  operations  archived\n");
  EXPECT_EQ(Error({"label", "delete", "Roma"}),
            "error: label 'Roma' is used by 1 operation; archive it instead\n");
  EXPECT_EQ(Ok({"label", "delete", "Trip"}), "Deleted label 'Trip'.\n");
  EXPECT_EQ(Error({"label", "add", "Roma"}),
            "error: label 'Roma' already exists\n");
}

TEST_F(CliLabelsTest, OperationsOfATripAreFoundByTheirLabel) {
  Ok({"label", "add", "Rome"});
  Ok({"label", "add", "Trip"});
  EXPECT_EQ(Ok({"expense", "Card EUR", "Restaurants", "12,5", "--date",
                "2026-08-03", "--label", "Trip", "--label", "Rome"}),
            "Added expense #1: 12.50 EUR from 'Card EUR' (Restaurants) on "
            "2026-08-03 [Rome, Trip].\n");
  EXPECT_EQ(Ok({"transfer", "Card EUR", "Cash EUR", "50", "--date",
                "2026-08-04", "--label", "Rome"}),
            "Added transfer #2: 50.00 EUR from 'Card EUR' to 'Cash EUR' on "
            "2026-08-04 [Rome].\n");
  Ok({"income", "Card EUR", "Зарплата", "100", "--date", "2026-08-05"});
  // A refund of an expense starts with the expense's labels.
  EXPECT_EQ(Ok({"refund", "--of", "1", "2", "--date", "2026-08-06"}),
            "Added refund #4 of expense #1: 2.00 EUR to 'Card EUR' "
            "(Restaurants) on 2026-08-06 [Rome, Trip].\n");

  EXPECT_EQ(Ok({"journal", "--label", "Rome"}),
            "#1  2026-08-03  expense   Card EUR             Restaurants  "
            "-12.50 EUR  refunded 2.00 of 12.50 [Rome, Trip]\n"
            "#2  2026-08-04  transfer  Card EUR → Cash EUR                "
            "50.00 EUR  [Rome]\n"
            "#4  2026-08-06  refund    Card EUR             Restaurants   "
            "+2.00 EUR  refund of #1 [Rome, Trip]\n");
  // Combined with the other filters.
  EXPECT_EQ(Ok({"journal", "--label", "Trip", "--account", "Cash EUR"}),
            "No operations.\n");
}

TEST_F(CliLabelsTest, ARefundKeepsTheArchivedLabelsOfItsExpense) {
  Ok({"label", "add", "Rome"});
  Ok({"label", "add", "Trip"});
  Ok({
      "expense",
      "Card EUR",
      "Restaurants",
      "30",
      "--label",
      "Rome",
      "--label",
      "Trip",
  });
  Ok({"label", "archive", "Trip"});

  EXPECT_EQ(Ok({"refund", "--of", "1", "5"}),
            "Added refund #2 of expense #1: 5.00 EUR to 'Card EUR' "
            "(Restaurants) on 2026-10-18 [Rome, Trip].\n");
  // Another archived label is still refused.
  Ok({"label", "add", "Old"});
  Ok({"label", "archive", "Old"});
  EXPECT_EQ(Error({"refund", "--of", "1", "5", "--label", "Old"}),
            "error: label 'Old' is archived; restore it to use it again\n");
}

TEST_F(CliLabelsTest, LabelErrorsSayWhy) {
  Ok({"label", "add", "Rome"});
  Ok({"label", "add", "Old"});
  Ok({"label", "archive", "Old"});

  // The CLI never creates a label: a typo is an error.
  EXPECT_EQ(
      Error({"expense", "Card EUR", "Restaurants", "10", "--label", "Rmoe"}),
      "error: no label 'Rmoe'; add it with 'label add'\n");
  EXPECT_EQ(
      Error({"expense", "Card EUR", "Restaurants", "10", "--label", "Old"}),
      "error: label 'Old' is archived; restore it to use it again\n");
  EXPECT_EQ(Error({"journal", "--label", "Rmoe"}),
            "error: no label named 'Rmoe'\n");
  EXPECT_EQ(Error({"label", "rename", "Rmoe", "Rome"}),
            "error: no label named 'Rmoe'\n");
  // Nothing was saved.
  EXPECT_EQ(Ok({"journal"}), "No operations.\n");
}

}  // namespace
}  // namespace mymoney::cli

# MyMoney

A personal finance tracker: income, expenses and transfers between accounts in several
currencies, balances and reports. Written in C++23 with a Qt Quick UI for **Android**
(main use) and a command-line interface for PC.

This is a personal learning project. Design comes first — see
[`docs/PROJECT_PLAN.md`](docs/PROJECT_PLAN.md) and the decision records in
[`docs/adr/`](docs/adr/).

**Status:** M8 (import from the old app) built — on Android and the desktop the Qt
app shows accounts with balances and their total in a chosen currency, manages accounts,
groups, categories and currencies, downloads exchange rates (ECB, CBR) or takes them by hand,
enters expenses, income, transfers (between currencies from an amount and a rate, pre-filled
with the market rate) and refunds (of a stored expense, or without a link), asks before an
account goes below zero or an expense's refunds exceed it, and browses, filters, edits and
deletes operations in the journal. A People tab shows what each person owes you or you owe
them; lending and paying back are transfers to and from a person, and an expense can be
split with people. Labels such as a trip mark operations across categories and accounts;
the journal filters by one. A Report tab (and `report` in the CLI) shows income and
expenses by category for a month, a year or a range, one currency at a time. `import` in the
CLI brings in the full history of the old app and checks it against the old app's own
registers. 626 unit tests (516 without Qt), plus an adb
smoke test of the Android back navigation (`tools/android-back-test.ps1`).

## Project layout

| Path | Target | What |
|---|---|---|
| `src/core/` | `mymoney_core` | domain logic, pure C++23 (no Qt) |
| `src/storage/` | `mymoney_storage` | SQLite storage, schema migrations, pure C++23 |
| `src/cli/` | `mymoney_cli_lib`, `mymoney_cli` → `mymoney-cli` | command-line interface, pure C++23, desktop only |
| `src/ui/` | `mymoney_ui` | QML module `MyMoney.UI` |
| `src/app/` | `mymoney_app` → `MyMoney` | Qt Quick application (Android, Windows, Linux) |
| `tests/` | `mymoney_{core,storage,cli}_tests` | GoogleTest unit tests, desktop only |
| `cmake/` | — | compiler options, dependencies, migration embedding |

## Using the CLI

A complete session, starting from an empty database:

```
mymoney-cli currency add EUR --digits 2
mymoney-cli currency add USD --digits 2

mymoney-cli account add "Card EUR" --currency EUR
mymoney-cli account add "Cash EUR" --currency EUR
mymoney-cli account add "Cash USD" --currency USD

mymoney-cli category add Salary --kind income
mymoney-cli group add Food --kind expense
mymoney-cli category add Groceries --group Food
mymoney-cli category add Restaurants --group Food

mymoney-cli income "Card EUR" Salary 3000 --date 2026-10-01
mymoney-cli transfer "Card EUR" "Cash EUR" 200 --date 2026-10-02
mymoney-cli transfer "Card EUR" "Cash USD" 100 --amount-in 108.50 --date 2026-10-03
mymoney-cli expense "Cash EUR" Restaurants 12.50 --comment lunch --date 2026-10-18

mymoney-cli journal --from 2026-10-01 --to 2026-10-31
mymoney-cli balance
```

`balance` then shows:

```
Card EUR   2700.00 EUR
Cash EUR    187.50 EUR
Cash USD    108.50 USD
Total EUR  2887.50 EUR
Total USD   108.50 USD
```

### Exchange rates

The app downloads the daily rates of the European Central Bank (ECB) and, for currencies the
ECB does not publish (KZT, ...), of the Bank of Russia (CBR); see ADR-0020. The CLI does not
download: save a feed and import it.

```
curl -o ecb.xml https://www.ecb.europa.eu/stats/eurofxref/eurofxref-daily.xml
mymoney-cli rate import ecb.xml
mymoney-cli rate list
mymoney-cli balance --in EUR
```

With the ECB rate 1 EUR = 1.0801 USD, `balance --in EUR` adds a converted total:

```
Card EUR        2700.00 EUR
Cash EUR         187.50 EUR
Cash USD         108.50 USD
Total EUR       2887.50 EUR
Total USD        108.50 USD
≈ Total in EUR  2987.95 EUR
```

A balance in a currency without a rate is not counted as 0: it is listed below the table.
The CBR feed is `https://www.cbr.ru/scripts/XML_daily.asp`; importing it adds RUB when a
currency's rate is quoted in RUB. Other commands:

```
mymoney-cli rate set USDT 0.9995 --quote USD            # a manual rate, today
mymoney-cli rate set KZT 0.19 --quote RUB --units 100 --date 2026-12-01
mymoney-cli rate list KZT                               # every rate of KZT
mymoney-cli currency set USDT --rates manual            # auto, ecb, cbr, manual, off
```

A manual rate is never replaced by a downloaded one. EUR is the root of all rates and has
none itself.

### Transfers at a rate, balances below zero

Between currencies, a transfer takes either the amount received or the rate used
(ADR-0021): `--rate X` means 1 unit sent = X units received, and the received amount is
rounded half away from zero.

```
mymoney-cli transfer "Card EUR" "Cash USD" 100 --rate 1.0842   # receives 108.42 USD
```

An operation that takes an account below zero is saved, and a line warns about it (the exit
code stays 0):

```
Added expense #6: 200.00 EUR from 'Cash EUR' (Restaurants) on 2026-10-19.
Warning: 'Cash EUR' goes below zero: -12.50 EUR on 2026-10-19.
```

An account that may go below zero (a credit card, a loan) never warns:

```
mymoney-cli account add "Credit card" --currency EUR --below-zero allowed
mymoney-cli account set "Cash EUR" --below-zero allowed      # or warn, the default
```

### Refunds

A refund is money back for an expense (ADR-0022). It has the expense's category and lowers
what was spent in it. `--of` names the expense by the `#id` that `journal` and the "Added"
lines show; without an amount the refund is what is not refunded yet, to the expense's
account (`--account` picks another account in the same currency). A refund without `--of`
(cashback, an expense older than the data) names its account and category:

```
mymoney-cli refund --of 6 50 --date 2026-10-25      # 50.00 EUR back of expense #6
mymoney-cli refund --of 6                           # the remaining 150.00 EUR
mymoney-cli refund "Card EUR" Groceries 1.50 --comment cashback
```

The journal shows how much of an expense came back:

```
#6  2026-10-19  expense  Cash EUR  Restaurants  -200.00 EUR  refunded 200.00 of 200.00
#7  2026-10-25  refund   Cash EUR  Restaurants   +50.00 EUR  refund of #6
```

Refunds that add up to more than their expense are saved with a warning line, like a
balance below zero.

### People and debts

People you lend to, borrow from or share bills with (ADR-0023) have a debt account per
currency, written `@Anna` or `@Anna:USD`. Its balance is what they owe you; below zero, what
you owe them. Lending and paying back are transfers; `@Anna` alone is a debt in the other
account's currency:

```
mymoney-cli person add Anna
mymoney-cli transfer "Card EUR" '@Anna' 100               # you lend Anna 100.00 EUR
mymoney-cli transfer '@Anna:USD' "Cash USD" 20             # she pays back in dollars
```

A shared bill is a joint expense: the account pays the total, each person's share becomes
their debt, and the category counts only your share. `--split` divides it equally (the
others' parts rounded down, the rest is yours):

```
mymoney-cli expense "Card EUR" Restaurants 90 --split "Anna,Boris"
mymoney-cli expense "Card EUR" Groceries 50 --share Anna=20 --share Boris=10
mymoney-cli people                     # who owes you, whom you owe; --in EUR: the totals
mymoney-cli journal --account '@Anna'  # everything with Anna, in all currencies
```

When a person pays for you, the expense is paid from their debt account (`@Anna:EUR`; the
currency is needed, as there is no other side): your category counts it, and you owe them.
An income on `@Anna:EUR` means she owes you more:

```
mymoney-cli expense '@Anna:EUR' Restaurants 30   # Anna paid your dinner
```

A joint expense cannot be refunded with `--of`: refund your share without a link and
settle the debts with transfers. `person archive` needs all of the person's debts at zero.

### Labels

A label marks the operations of one occasion — a trip, a renovation — across categories and
accounts (ADR-0024). Add it first; the CLI never creates a label from a typo:

```
mymoney-cli label add "Rome 2027"
mymoney-cli expense "Card EUR" Restaurants 45 --label "Rome 2027"   # --label may repeat
mymoney-cli refund --of 12 20          # a refund gets the expense's labels
mymoney-cli journal --label "Rome 2027"  # what the trip cost
mymoney-cli labels                     # each label and its number of operations; --all
```

`label archive` keeps a label on its operations but no new one gets it; `label delete`
works only for a label no operation has. `label rename` changes it everywhere.

### Income and expenses

`report` adds up a period's income and expenses by category, one currency at a time
(ADR-0025). Without dates it shows the current month:

```
mymoney-cli report --from 2026-10-01 --to 2026-10-31
```
```
2026-10-01 – 2026-10-31

EUR
Expenses           447.90
  Food             398.90
    Groceries      312.40
    Restaurants     86.50
  Transport         49.00
Income            3000.00
  Salary          3000.00
Net              +2552.10
```

Transfers are not income or expenses; a refund lowers its category in the month it came back.
A joint expense counts only your share. `--account`, `--category` (or a group), `--label`
and `--currency` narrow it down, e.g. `report --label "Rome 2027"` for what a trip cost by
category.

### Import from the old app

`import` reads the backup file of the old app (the 1C one this project replaces) into the
database, all or nothing (ADR-0026):

```
mymoney-cli --db imported.sqlite import BackUp.xml
```
```
Reading BackUp.xml ...
Imported 1 000 of 2 400 documents (41%)
Imported 2 000 of 2 400 documents (83%)
Imported 2 400 of 2 400 documents (100%)
Checking against the old app's registers ...
Imported 2 400 documents of the old app as 2 390 operations.
12 accounts (5 archived), 40 categories in 8 groups, 6 people, 9 labels.
The balances and the report match the old app's registers.
Report: imported.sqlite.import.txt
  Catalogues changed: 7
  Skipped (changes nothing): 4
  Expense paid from a person's debt account: 3
```

Wallets become accounts (those no longer offered for any operation are archived), the
category tree becomes groups and categories, people and labels are kept, and every document
is mapped by the old app's own posting rules. The importer then replays the old app's
registers from the same documents and compares every account's balance at every month end
and the report month by month; a difference stops the import and nothing is saved. The
progress lines go to stderr.

The report (`<database>.import.txt`, or `--report FILE`) lists every document not imported
one to one: skipped, turned into a refund, split, paid from a person's debt account, and
the categories that were merged, split or renamed. It and the backup hold private data;
`.gitignore` keeps `BackUp*.xml` and `*.import.txt` out of git.

A database that already has data is replaced, after a yes (ADR-0026 amendment):

```
mymoney.sqlite already has data:
12 accounts, 940 operations, 35 categories, 3 people, 2 labels, 4 currencies.
Delete all of it and import the backup? [y/N]
```

Everything in it is deleted, rates and settings too, in the same transaction as the import:
if the import fails, the data is still there. Before that, the data is copied to
`<database>.before-import-<date>-<time>.sqlite` next to it; the output names the file, and
you delete it once the import looks right. `--replace` answers yes in advance. Without a
terminal (a script, a pipe) and without `--replace`, the command refuses and says what the
database holds.

`mymoney-cli --help` lists all commands. Accounts and categories are referred to by name
(names are unique). The database is `%LOCALAPPDATA%\MyMoney\mymoney.sqlite` on Windows and
`~/.local/share/MyMoney/mymoney.sqlite` on Linux; `--db FILE` uses another one.

**PowerShell:** quote amounts written with a comma — `"12,50"`. Unquoted, PowerShell
treats the comma as its array operator and passes `12` and `50` as two arguments. Quote
people too — `'@Anna'`: unquoted, `@Anna` is PowerShell's splatting and passes nothing.

## Requirements

Versions used during development:

| Tool | Version |
|---|---|
| Qt | 6.12.1 (MSVC 2022 64-bit, Android arm64-v8a and x86_64) |
| Qt Creator | 21.0.0 |
| CMake / Ninja | 3.30 or newer / 1.12 (shipped with the Qt installer) |
| Windows compiler | MSVC from Visual Studio 2026 |
| Linux compiler | GCC 15 (Ubuntu 26.04) |
| Android | JDK 17, SDK platform 37, NDK 30.0.16248370 (the NDK Qt 6.12.1 is built with) |

CMake downloads the pinned dependencies itself: SQLite, GoogleTest 1.18.0 and, for Android,
KDAB's prebuilt OpenSSL (`android_openssl`, 61 MB, for HTTPS) - see `cmake/Dependencies.cmake`.

## Build

### Qt Creator (desktop and Android)

Open `CMakeLists.txt` in Qt Creator and select the kits:

- *Desktop Qt 6.12.1 MSVC2022 64bit* — daily development, tests, debugging;
- *Qt 6.12.1 for Android x86_64* — the emulator;
- *Qt 6.12.1 for Android arm64-v8a* — a phone.

Android builds are done only through Qt Creator kits.

### Command line (Windows)

Use **Developer PowerShell for VS 2026** (Start menu): it provides the MSVC compiler
environment together with CMake and Ninja (Visual Studio's own copies). A normal PowerShell
does not find `cmake` or `cl`.

Without Qt (core, CLI, tests):

```
cmake --preset windows-noui-debug
cmake --build --preset windows-noui-debug
ctest --preset windows-noui-debug
```

With Qt, add a local, git-ignored `CMakeUserPresets.json` that tells CMake where Qt is:

```json
{
  "version": 6,
  "configurePresets": [
    {
      "name": "local-windows-debug",
      "inherits": "windows-debug",
      "binaryDir": "${sourceDir}/build/windows-debug",
      "cacheVariables": { "CMAKE_PREFIX_PATH": "C:/Qt/6.12.1/msvc2022_64" }
    },
    {
      "name": "local-windows-release",
      "inherits": "windows-release",
      "binaryDir": "${sourceDir}/build/windows-release",
      "installDir": "${sourceDir}/dist/windows-release",
      "cacheVariables": { "CMAKE_PREFIX_PATH": "C:/Qt/6.12.1/msvc2022_64" }
    }
  ],
  "buildPresets": [
    { "name": "local-windows-debug", "configurePreset": "local-windows-debug" },
    { "name": "local-windows-release", "configurePreset": "local-windows-release" }
  ],
  "testPresets": [{ "name": "local-windows-debug", "configurePreset": "local-windows-debug" }]
}
```

```
cmake --preset local-windows-debug
cmake --build --preset local-windows-debug
ctest --preset local-windows-debug
```

### A runnable copy (no Qt on `PATH` needed)

The `install` step creates a self-contained folder `dist/<preset>/` with `MyMoney.exe`,
`mymoney-cli.exe` and every Qt library, plugin and QML module they need:

```
cmake --build --preset local-windows-release --target install
dist\windows-release\bin\MyMoney.exe
```

The folder name comes from `installDir` in the local preset above.

### Command line (Linux)

```
cmake --preset linux-noui-debug
cmake --build --preset linux-noui-debug
ctest --preset linux-noui-debug
```

## Code style

[Google C++ Style](https://google.github.io/styleguide/cppguide.html) with `.cpp` files
([ADR-0008](docs/adr/0008-google-cpp-style.md), [ADR-0011](docs/adr/0011-build-system-and-skeleton.md)).
`.clang-format` and `.clang-tidy` define the rules; all clang-tidy findings are errors.

# ADR-0025: Income/expense report (M7f)

- **Status:** Accepted · 2026-12-10
- **Plan items:** D33, M7f
- **Builds on:** ADR-0004 (per currency), ADR-0006 (operations and movements), ADR-0009
  (no conversion in this report), ADR-0015 (category groups), ADR-0016 (tabs), ADR-0019
  (journal: month navigation, filters), ADR-0020 (display currency), ADR-0022 (refunds),
  ADR-0023 (joint expenses), ADR-0024 (labels)

## Context

The report answers "where did the money go, and where did it come from" for a period: income
and expenses by category, per currency. M7 was split so that the report comes last
(PROJECT_PLAN, M7): refunds, joint expenses and labels exist now, and earlier ADRs already
fixed how they count:

- an expense with shares counts only **your share**: the payer's movement and the shares
  carry the same category, so their sum is your part (ADR-0023);
- a refund counts **on its own date** in its expense's category, as a negative expense
  (ADR-0022, cash basis);
- amounts are summed **per currency**, without conversion (ADR-0004, ADR-0009);
- a group's total is the sum of its categories; operations never point at a group
  (ADR-0015);
- the label filter is `OperationFilter::label_id` (ADR-0024).

Decided with the user on 2026-12-10: the report is a **fourth tab**; it shows **one currency
at a time**; the period is a **month, a year or a custom range**; with an account filter a
joint expense still counts **your share**.

## Decision

1. **What is summed.** For the operations that match a filter, the movements that have a
   category, grouped by category and the currency of the movement's account. Transfers
   (including lending and repaying, ADR-0023) have no category and never count. Expense
   categories go to *Expenses*, income categories to *Income*.

2. **The filter is the journal's `OperationFilter`**, applied to **operations**, not to
   movements: period (`from`, `to`), account, category (a group: any of its categories) and
   label. With an account filter a joint expense paid from that account counts your share
   (90.00 paid, 30.00 yours: *Food* 30.00), not what left the account. `order` and `limit`
   do not apply. The account picker offers your own accounts; there is no person filter.

3. **Repository:** `OperationRepository::SumByCategory(const OperationFilter&)` returns one
   row per (category, currency): `CategorySum{category_id, currency, minor_units}`. In
   SQLite one `GROUP BY` over the movements of the matching operations, with the same
   `WHERE` as `List`; the movements are never loaded. The fakes mirror it; the contract
   tests cover both.

4. **Service:** `ReportService::Build(filter)` in `core` returns a `Report`: for each
   currency that has sums, an *Expenses* and an *Income* tree with totals.
   - Tree: groups with their categories, and categories without a group, at the top level.
     A group's total is the sum of its categories. Rows without a sum in the period are
     left out; archived categories with a sum are shown.
   - Amounts are shown as **positive** numbers in both sections (spent 120.00, earned
     2000.00). An expense category with more refunds than spending in the period shows a
     negative amount (−20.00); that is correct, not an error.
   - **Net** = income total − expenses total, with its sign.
   - Order: at each level the largest amount first, then by name.

5. **App: a *Report* tab** after *People* (Accounts · Journal · People · Report). Back on it
   shows Accounts, like the other tabs (ADR-0019 amendment).
   - Header: *Report* and a *Filter* button; below it the period with ‹ › and a
     *Month / Year* switch. ‹ › move by a month or a year.
   - A **currency chooser** lists the currencies that have sums in the period. It starts
     with the Accounts page's display currency (ADR-0020) when that one has sums, else the
     first by code; the choice is kept while the app runs. Without any sums the page reads
     *"No income or expenses in this period"*.
   - Body: *Expenses* with its total, its rows (groups bold, their categories indented),
     then *Income* the same way, then *Net* (green when positive, red when negative).
   - **Filter dialog** (like the journal's): account, category or group, label, and a
     custom **range** (from – to). While a range is set, ‹ › and the switch are hidden and
     a chip *"1 Jan – 15 Mar 2026 ×"* clears it; other filters show as chips too.
   - **A tap on a category** in month mode opens the Journal tab at that month, filtered by
     that category and the report's account and label. In year and range mode the rows are
     not tappable: the journal shows one month at a time.
   - The report reloads when an operation, category or label is saved or deleted, like the
     journal.
   - Qt side: a `ReportModel` (flat list: section, depth, group or category, name, amount
     text) with the period, currency and filter as properties.

6. **CLI:** `report [--from D] [--to D] [--account NAME] [--category NAME] [--label NAME]
   [--currency CODE]`. Without dates: the current month. It prints, per currency (or only
   `--currency`), the trees as indented lines with right-aligned amounts:

   ```text
   1 Dec 2026 – 31 Dec 2026
   EUR
   Expenses           135.00
     Food              95.00
       Groceries       55.00
       Restaurants     40.00
     Transport         40.00
   Income            2000.00
     Salary          2000.00
   Net              +1865.00
   ```

7. **Not in M7f:** charts (Qt Graphs, PROJECT_PLAN "Later"), conversion into one currency,
   collapsing groups, percentages, comparing periods, a journal with a date range (which
   would make rows tappable in year and range mode).

8. **Tests:** in `core` the tree (group totals, hidden empty rows, order, sections), your
   share with and without an account filter, refunds in their own period and a negative
   category, the label and category filters; `SumByCategory` in the contract tests
   (filters, currencies, transfers left out); the model's period navigation, currency
   choice and drill-down filter in `mymoney_ui_tests`; `report` in the CLI tests. The back
   test gets a *Report tab* check.

## Alternatives considered

- **A page in the Accounts menu** instead of a tab. Keeps three tabs but needs two taps for
  something looked at often. The user chose the tab.
- **All currencies on one page**, or **a converted total** in the display currency (each
  operation at its own date's rate). One page per currency keeps the screen short; a
  converted total needs an ADR-0004 amendment and rates for every day. Rejected for now.
- **Month only** (simplest) or **month and year** without a range. A trip or a quarter needs
  a range. The user chose all three.
- **The account filter on movements** (what left the account: 90.00). Answers a different
  question, and the same filter would mean something else in the journal. Rejected: the
  report counts what things cost you.
- **Summing in C++ over `List`.** Loads every operation of a year with its movements and
  labels; one `GROUP BY` in SQL does not. Rejected.

## Consequences

- `OperationRepository` gets one more method; its filter `WHERE` is shared by `List` and
  `SumByCategory`, so the two can never disagree about which operations match.
- The tab bar has four buttons; on a narrow phone their texts must still fit.
- The month in the old app's report (PROJECT_PLAN, M7f "done when") is checked by the user;
  the full history only after the import (M8).

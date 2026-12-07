# ADR-0021: Exchange rate in transfers and the balance check (M7b)

- **Status:** Accepted · 2026-12-07
- **Plan items:** D29, M7b
- **Builds on:** ADR-0006 (operations and movements), ADR-0012 (domain model), ADR-0014 (CLI),
  ADR-0017 (operation form), ADR-0019 (editing), ADR-0020 (exchange rates)

## Context

A transfer between accounts in different currencies stores two amounts (ADR-0006): what
leaves the source and what reaches the target. Until now the form asked for both amounts.
In practice one knows an amount and a rate (from the bank or the exchange office), in
either direction: `1 USD = 0.92 EUR` or `1 EUR = 1.0801 USD`. The old app worked the same
way, and its history (M8) must give the same amounts.

The form also never warned about mistakes that take an account below zero, e.g. an expense
entered on the wrong card. Some accounts are meant to be negative: credit cards, loans, and
the debt accounts of M7d.

## Decision

1. **The stored truth stays the two amounts.** The rate is not stored; for a stored
   transfer it is shown as the ratio of its amounts.

2. **Three linked fields** in the form, for a transfer between currencies only: amount out,
   amount received, and the rate. **The two last edited are kept, the third is calculated.**
   A field the user has not typed in counts as older than every typed one. The rules live in
   a pure C++ class in `core` (`TransferAmounts`), so they are tested without Qt;
   `OperationEditor` holds one and copies its texts to QML. A calculated value never feeds
   back into an edit, so there are no update loops.

3. **Rate direction:** the rate reads in the direction where it is 1 or more
   (`1 EUR = 90.2736 RUB`, not `1 RUB = 0.0111 EUR`). A flip button switches it; the choice
   is not remembered, every new form starts with the ≥ 1 direction again. Flipping keeps
   both amounts and shows the inverse rate.

4. **Pre-filled market rate:** for a new transfer the rate starts as the market rate on the
   operation's date, from `ConversionService` (ADR-0020 chains, e.g. USD → EUR → RUB). It
   counts as the oldest field, so typing an amount out calculates the amount received from
   it. When the date or an account changes, the market rate is fetched again, as long as the
   user has not typed a rate. Without a chain of rates the rate field starts empty.
   Editing a stored transfer starts with its two amounts as the two kept fields.

5. **Numbers:**
   - A typed rate is read like a stored rate: at most 10 whole digits and 8 decimals,
     `.` or `,` (`ParseRateValue`); zero is refused.
   - An amount calculated from an amount and a rate is rounded **half away from zero** to
     the target currency's minor units (the same rule as ADR-0020's conversion, and the old
     app's), with `MultiplyDivideRounded` (128-bit intermediate).
   - A calculated rate is shown with 6 significant digits, trailing zeros removed
     (`90.2736`, `0.0110774`); a typed rate keeps the user's text.

6. **Accounts that may go below zero:** a new account setting (migration 0005,
   `account.allow_negative`, `0` or `1`, default `0`), in `Account`, `NewAccount` and
   `AccountRepository::SetAllowNegative`, mirrored by the fakes and covered by the contract
   tests. The account form gets a switch *"May go below zero (credit card, loan)"*. The M7d
   debt accounts will get it set.

7. **Balance check:** when an operation is saved, edited or deleted, every account whose
   balance the change **lowers** on some day (an expense, the source of a transfer, an
   edited operation with a smaller amount or an earlier date, a deleted income) is checked,
   unless it may go below zero. The check takes the **end-of-day balances from the earliest
   changed date on**, with the change applied; if any of them is below zero, it warns. There
   is no order within a day: an income later the same day covers an expense.
   - `core`: `BalanceService` gets `CheckDraft(draft, replaced)` and `CheckDelete(id)`,
     returning a list of warnings `{account, lowest balance, first day it is reached}`.
     Post/Update/Delete do not change: the warning is advice, not a rule.
   - `storage`: one new query, the lowest end-of-day balance of an account within a date
     range, as SQL with a running sum (window function); the fakes compute the same, and the
     contract tests compare both. The change only shifts the balances by a constant per date
     range, so a few such queries give the answer without loading movements.
   - Message: *"Card EUR goes below zero: −12.50 EUR on 5 Dec 2026."*

8. **UI:** `save()` and `deleteOperation()` check first. With warnings they return false and
   set `warningText`; the form shows a dialog *"… Save anyway?"* (or *Delete anyway?*), and
   on Yes calls `save(true)` / `deleteOperation(true)`. The dialog follows the Android back
   rules (`focus: true`, `closePolicy`), and the back test is extended to it.

9. **CLI:**
   - `transfer <from> <to> <amount> --rate X`: `1 <from currency> = X <to currency>`; the
     received amount is calculated and rounded as in point 5. `--rate` and `--amount-in`
     exclude each other; for one currency both are refused, as `--amount-in` is today.
   - `expense`, `income`, `transfer`: the operation is saved, and a warning line is printed
     for each account below zero. The exit code stays 0, so
     scripts and the M8 import are not blocked.
   - `account add <name> --currency CODE [--below-zero allowed|warn]` and a new
     `account set <name> --below-zero allowed|warn`; `account list` shows *"may go below
     zero"*.

10. **Tests:** `TransferAmounts` (every edit order, both directions, rounding, flipping,
    empty and invalid fields), the market rate through chains, the balance check (same-day
    order, edits that move an operation in time, deletes, flagged accounts) in `core`; the
    new query and `allow_negative` in the contract tests; the form's linked fields and the
    confirmation in `mymoney_ui_tests`; `--rate`, `--below-zero` and the warnings in the CLI
    tests.

## Alternatives considered

- **Store the rate with the transfer.** It would repeat what the two amounts already say,
  and could disagree with them after rounding. Rejected.
- **Remember the rate direction per currency pair** (in the `setting` table). Not needed: the
  ≥ 1 direction is the usual way to quote a rate. Can be added later.
- **Warn only when the lowest balance gets worse than before the change.** Fewer warnings
  for accounts that are already negative, but credit cards would still warn on almost every
  expense; the per-account setting solves that case, so the simpler rule is kept.
- **Refuse below zero in the CLI unless `--allow-negative`.** Would block scripts and the
  import, where negative history is normal.

## Consequences

- A cross-currency transfer takes an amount and, if the market rate is not the one used,
  a rate.
- Saving can take one more tap (the confirmation) when an account would go below zero.
- Accounts get a second flag next to *archived*; the account form and the CLI grow by one
  option.
- The balance check adds a few SQL queries per save; they use the existing index of
  movements by account (`movement_by_account`).
